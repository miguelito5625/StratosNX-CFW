#include "BoxArtDownloader.hpp"

#include <nxui/core/ThreadPool.hpp>
#include <nxui/third_party/stb/stb_image.h>

#ifdef __SWITCH__
#include <curl/curl.h>
#include <switch.h>
#include <switchu/tls_roots.hpp>
#endif

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <sys/stat.h>
#include <unordered_map>

namespace xciflow {
namespace {

constexpr const char* kCardsCacheDir   = "sdmc:/config/SwitchU/cards";
constexpr const char* kBoxArtCustomDir = "sdmc:/switch/xci_loader/boxart";
constexpr const char* kCertsDir        = "sdmc:/switch/SwitchU/cards/certs/";
constexpr const char* kGameTdbSdPath   = "sdmc:/switch/SwitchU/cards/gametdb.tsv";
constexpr const char* kGameTdbRomPath  = "romfs:/gametdb.tsv";
constexpr const char* kSteamGridDbBase = "https://www.steamgriddb.com/api/v2";

constexpr std::size_t kMaxImageBytes = 6u * 1024u * 1024u;
constexpr std::size_t kMaxJsonBytes  = 512u * 1024u;

void pinBoxWorker() {
#ifdef __SWITCH__
    nxui::moveToWorkerCores();
    svcSetThreadPriority(CUR_THREAD_HANDLE, 0x3B);
#endif
}

bool isValidSwitchTitleId(std::uint64_t tid) {
    return (tid != 0 && (tid >> 56) < 0xFDULL);
}

std::uint64_t extractTitleIdFromPath(const std::string& path) {
    if (path.empty()) return 0;
    const char* s = path.c_str();
    for (const char* p = s; *p; ++p) {
        if (*p == '[' || *p == '(' || *p == ' ' || *p == '_' || *p == '/') {
            const char* q = p + 1;
            int hex = 0;
            while (hex < 16 && std::isxdigit(static_cast<unsigned char>(q[hex]))) ++hex;
            if (hex == 16 && !std::isxdigit(static_cast<unsigned char>(q[16]))) {
                char tmp[17]{};
                std::memcpy(tmp, q, 16);
                const std::uint64_t tid = std::strtoull(tmp, nullptr, 16);
                if (isValidSwitchTitleId(tid) && (tid >> 48) == 0x0100ULL) {
                    return tid & ~0xFFFULL;
                }
            }
        }
    }
    return 0;
}

void popUtf8Char(std::string& s) {
    while (!s.empty()) {
        const unsigned char c = static_cast<unsigned char>(s.back());
        s.pop_back();
        if ((c & 0xC0u) != 0x80u) break;
    }
}

std::string fitTextWidth(const std::string& raw, nxui::Font* font, float scale, float maxW) {
    if (!font || raw.empty()) return raw;
    if (font->measure(raw).x * scale <= maxW) return raw;
    std::string out = raw;
    while (out.size() > 3 && font->measure(out + "...").x * scale > maxW) {
        popUtf8Char(out);
    }
    return out + "...";
}

bool fileLooksNonEmpty(const std::string& path) {
    struct stat st{};
    return (stat(path.c_str(), &st) == 0 && st.st_size > 64);
}

#ifdef __SWITCH__

std::string percentEncode(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 16);
    for (unsigned char c : s) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            out += static_cast<char>(c);
        } else {
            char buf[4]{};
            std::snprintf(buf, sizeof(buf), "%%%02X", c);
            out += buf;
        }
    }
    return out;
}

bool isValidVerticalPicture(const std::string& body) {
    if (body.size() <= 64 || body.size() > kMaxImageBytes) return false;
    const auto b0 = static_cast<unsigned char>(body[0]);
    const auto b1 = static_cast<unsigned char>(body[1]);
    const bool isJpg = (b0 == 0xFF && b1 == 0xD8);
    const bool isPng = (body.size() >= 8 && body.compare(1, 3, "PNG") == 0);
    if (!isJpg && !isPng) return false;

    int w = 0, h = 0, ch = 0;
    if (!stbi_info_from_memory(reinterpret_cast<const stbi_uc*>(body.data()),
                               static_cast<int>(body.size()), &w, &h, &ch)) {
        return false;
    }
    if (w < 60 || h < 80 || w > 4096 || h > 4096) return false;
    if (static_cast<long long>(w) * h > 4LL * 1024 * 1024) return false;
    // Ensure portrait/vertical box aspect ratio (reject square or landscape icons)
    return (static_cast<float>(h) / static_cast<float>(w)) >= 1.15f;
}

bool writeFileAtomic(const std::string& path, const std::string& data) {
    std::error_code ec;
    std::filesystem::create_directories(kCardsCacheDir, ec);
    const std::string tmp = path + ".boxpart";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        out.write(data.data(), static_cast<std::streamsize>(data.size()));
        out.flush();
        if (!out) return false;
    }
    std::filesystem::remove(path, ec);
    ec.clear();
    std::filesystem::rename(tmp, path, ec);
    if (ec) {
        std::filesystem::remove(tmp, ec);
        return false;
    }
    return true;
}

struct CurlMemBuf {
    std::string data;
    std::size_t maxBytes = kMaxImageBytes;
};

size_t curlWriteCb(char* ptr, size_t size, size_t nmemb, void* userdata) {
    const std::size_t total = size * nmemb;
    auto* buf = static_cast<CurlMemBuf*>(userdata);
    if (!buf || buf->data.size() + total > buf->maxBytes) return 0;
    buf->data.append(ptr, total);
    return total;
}

struct CurlProgressCtx {
    const std::atomic<bool>* stop = nullptr;
    std::function<void(float)> onProgress;
    float lastReported = -1.f;
};

int curlXferCb(void* clientp, curl_off_t dltotal, curl_off_t dlnow, curl_off_t, curl_off_t) {
    auto* ctx = static_cast<CurlProgressCtx*>(clientp);
    if (!ctx) return 0;
    if (ctx->stop && ctx->stop->load(std::memory_order_acquire)) return 1;
    if (ctx->onProgress && dltotal > 0 && dlnow >= 0) {
        const float p = std::clamp(static_cast<float>(dlnow) / static_cast<float>(dltotal), 0.f, 1.f);
        if (p - ctx->lastReported >= 0.02f || p >= 0.99f) {
            ctx->lastReported = p;
            ctx->onProgress(p);
        }
    }
    return 0;
}

long httpGet(CURL* curl,
             const std::string& url,
             std::string& outBody,
             std::size_t maxBytes,
             const std::atomic<bool>& stop,
             const std::vector<std::string>& headers = {},
             std::function<void(float)> onProgress = {},
             long connectTimeoutSec = 6L,
             long timeoutSec = 18L) {
    outBody.clear();
    if (!curl || stop.load(std::memory_order_acquire)) return 0;

    if (url.find("gametdb.com") != std::string::npos) {
        switchu::tls::preferRoot(url, "isrg-root-x1.pem");
    }

    CurlMemBuf mem{};
    mem.maxBytes = maxBytes;
    CurlProgressCtx prog{};
    prog.stop = &stop;
    prog.onProgress = std::move(onProgress);

    curl_easy_reset(curl);
    curl_slist* hdrList = nullptr;
    for (const std::string& h : headers) {
        hdrList = curl_slist_append(hdrList, h.c_str());
    }

    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "StratosNX-XCIFlow");
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, connectTimeoutSec);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, timeoutSec);
    curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "");
    if (hdrList) curl_easy_setopt(curl, CURLOPT_HTTPHEADER, hdrList);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, curlWriteCb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &mem);
    curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, curlXferCb);
    curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &prog);

    long status = 0;
    const CURLcode rc = switchu::tls::perform(curl, url, kCertsDir, [&]() { mem.data.clear(); });
    if (rc == CURLE_OK) {
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
        outBody = std::move(mem.data);
    }
    if (hdrList) curl_slist_free_all(hdrList);
    return status;
}

struct GameTdbEntry {
    std::string code;
    char region = 'U';
};

const std::unordered_map<std::string, GameTdbEntry>& loadGameTdbIndex() {
    static std::unordered_map<std::string, GameTdbEntry> index;
    static bool loaded = false;
    if (loaded) return index;
    loaded = true;

    std::ifstream in(kGameTdbSdPath);
    if (!in) in.open(kGameTdbRomPath);
    if (!in) return index;

    std::string line;
    while (std::getline(in, line)) {
        const std::size_t a = line.find('\t');
        const std::size_t b = (a == std::string::npos) ? std::string::npos : line.find('\t', a + 1);
        if (b == std::string::npos || b + 1 >= line.size()) continue;
        index[line.substr(0, a)] = GameTdbEntry{line.substr(a + 1, b - a - 1), line[b + 1]};
    }
    return index;
}

std::vector<std::string> nameVariants(const std::string& name) {
    std::vector<std::string> out;
    if (name.empty()) return out;
    out.push_back(name);
    for (const char* cut : {": ", " - ", " – ", "™", "®"}) {
        const std::size_t at = name.find(cut);
        if (at != std::string::npos && at > 2) {
            std::string trimmed = name.substr(0, at);
            while (!trimmed.empty() && std::isspace(static_cast<unsigned char>(trimmed.back()))) {
                trimmed.pop_back();
            }
            if (!trimmed.empty() && std::find(out.begin(), out.end(), trimmed) == out.end()) {
                out.push_back(std::move(trimmed));
            }
        }
    }
    return out;
}

// Source 1: GameTDB official Nintendo Switch retail box covers
bool tryDownloadGameTdb(CURL* curl,
                        const std::string& gameName,
                        const std::string& cartCode,
                        const std::atomic<bool>& stop,
                        const std::function<void(float)>& onProgress,
                        std::string& outBytes) {
    const auto& index = loadGameTdbIndex();

    struct CodeCandidate {
        std::string code;
        char region;
    };
    std::vector<CodeCandidate> candidates;
    auto pushUnique = [&](const std::string& code, char region) {
        if (code.empty()) return;
        for (const auto& c : candidates) {
            if (c.code == code) return;
        }
        candidates.push_back({code, region});
    };

    // 1a. Lookup by normalized game name in gametdb.tsv
    for (const std::string& variant : nameVariants(gameName)) {
        const std::string key = BoxArtDownloader::normalizeGameTdbName(variant);
        if (key.empty()) continue;
        auto it = index.find(key);
        if (it != index.end()) {
            pushUnique(it->second.code, it->second.region);
        }
    }

    // 1b. Direct product code extracted from XCI cartridge header (e.g. LA-H-AABPA -> AABPA)
    const std::string directCode = BoxArtDownloader::extractCartProductCode(cartCode);
    if (!directCode.empty()) {
        pushUnique(directCode, 'U');
    }

    static constexpr const char* kRegionOrders[3][3] = {
        {"US", "EN", "JA"},
        {"EN", "US", "JA"},
        {"JA", "US", "EN"},
    };

    for (const auto& cand : candidates) {
        if (stop.load(std::memory_order_acquire)) return false;
        const int pick = (cand.region == 'E') ? 1 : ((cand.region == 'J') ? 2 : 0);
        for (const char* reg : kRegionOrders[pick]) {
            if (stop.load(std::memory_order_acquire)) return false;
            const std::string url = std::string("https://art.gametdb.com/switch/coverM/") + reg + "/" + cand.code + ".jpg";
            std::string body;
            const long status = httpGet(curl, url, body, kMaxImageBytes, stop, {}, onProgress, 6L, 16L);
            if (status == 200 && isValidVerticalPicture(body)) {
                outBytes = std::move(body);
                return true;
            }
            if (status == 0) {
                // Network unreachable on this attempt -> move on to fallback source
                return false;
            }
        }
    }
    return false;
}

// Source 2: Libretro Thumbnails Nintendo Switch Boxarts (no API key required)
bool tryDownloadLibretro(CURL* curl,
                         const std::string& gameName,
                         const std::atomic<bool>& stop,
                         const std::function<void(float)>& onProgress,
                         std::string& outBytes) {
    if (gameName.empty()) return false;
    std::vector<std::string> files;
    for (const std::string& variant : nameVariants(gameName)) {
        const std::string clean = BoxArtDownloader::sanitizeLibretroName(variant);
        if (clean.empty()) continue;
        files.push_back(clean + ".png");
        files.push_back(clean + " (USA).png");
        if (files.size() >= 4) break;
    }

    for (const std::string& fname : files) {
        if (stop.load(std::memory_order_acquire)) return false;
        const std::string url = "https://thumbnails.libretro.com/Nintendo%20-%20Switch/Named_Boxarts/" + percentEncode(fname);
        std::string body;
        const long status = httpGet(curl, url, body, kMaxImageBytes, stop, {}, onProgress, 6L, 16L);
        if (status == 200 && isValidVerticalPicture(body)) {
            outBytes = std::move(body);
            return true;
        }
        if (status == 0) return false;
    }
    return false;
}

// Source 3: SteamGridDB vertical 600x900 grids (uses optional API key from settings.json)
bool tryDownloadSteamGridDb(CURL* curl,
                            const std::string& gameName,
                            const std::string& apiKey,
                            const std::atomic<bool>& stop,
                            const std::function<void(float)>& onProgress,
                            std::string& outBytes) {
    if (apiKey.empty() || gameName.empty()) return false;
    const std::vector<std::string> headers = {
        "Authorization: Bearer " + apiKey,
        "Accept: application/json",
    };

    long long gameId = -1;
    for (const std::string& variant : nameVariants(gameName)) {
        if (stop.load(std::memory_order_acquire)) return false;
        std::string searchBody;
        const std::string searchUrl = std::string(kSteamGridDbBase) + "/search/autocomplete/" + percentEncode(variant);
        const long st = httpGet(curl, searchUrl, searchBody, kMaxJsonBytes, stop, headers, {}, 6L, 12L);
        if (st != 200 || searchBody.empty()) continue;
        const auto j = nlohmann::json::parse(searchBody, nullptr, false);
        if (!j.is_object() || !j.contains("data") || !j["data"].is_array() || j["data"].empty()) continue;

        gameId = j["data"][0].value("id", -1LL);
        const std::string wantKey = BoxArtDownloader::normalizeGameTdbName(variant);
        if (!wantKey.empty()) {
            for (const auto& entry : j["data"]) {
                if (entry.is_object() && entry.value("id", -1LL) > 0 &&
                    BoxArtDownloader::normalizeGameTdbName(entry.value("name", std::string())) == wantKey) {
                    gameId = entry.value("id", -1LL);
                    break;
                }
            }
        }
        if (gameId > 0) break;
    }
    if (gameId <= 0) return false;

    std::string gridJson;
    const std::string gridUrl = std::string(kSteamGridDbBase) + "/grids/game/" + std::to_string(gameId)
        + "?dimensions=600x900&types=static&mimes=image/png,image/jpeg&nsfw=false&humor=false";
    if (httpGet(curl, gridUrl, gridJson, kMaxJsonBytes, stop, headers, {}, 6L, 12L) != 200 || gridJson.empty()) {
        return false;
    }

    const auto gj = nlohmann::json::parse(gridJson, nullptr, false);
    if (!gj.is_object() || !gj.contains("data") || !gj["data"].is_array()) return false;

    int tries = 0;
    for (const auto& asset : gj["data"]) {
        if (stop.load(std::memory_order_acquire) || tries >= 4) break;
        if (!asset.is_object()) continue;
        const std::string imgUrl = asset.value("url", std::string());
        if (imgUrl.empty()) continue;
        ++tries;
        std::string body;
        const long st = httpGet(curl, imgUrl, body, kMaxImageBytes, stop, {}, onProgress, 6L, 18L);
        if (st == 200 && isValidVerticalPicture(body)) {
            outBytes = std::move(body);
            return true;
        }
        if (st == 0) return false;
    }
    return false;
}

#endif // __SWITCH__

} // namespace

BoxArtDownloader::~BoxArtDownloader() {
    stop();
}

std::uint64_t BoxArtDownloader::resolveBaseTitleId(const cards::Game& g) {
    if (isValidSwitchTitleId(g.xciTitleId)) return g.xciTitleId & ~0xFFFULL;
    if (isValidSwitchTitleId(g.id) && (g.id >> 48) == 0x0100ULL) return g.id & ~0xFFFULL;
    const std::uint64_t fromPath = extractTitleIdFromPath(g.xciPath);
    if (fromPath != 0) return fromPath;
    return extractTitleIdFromPath(g.path);
}

std::string BoxArtDownloader::formatTitleIdHex(std::uint64_t baseTid) {
    char buf[17]{};
    std::snprintf(buf, sizeof(buf), "%016llX", static_cast<unsigned long long>(baseTid & ~0xFFFULL));
    return buf;
}

// Same normalization as GameTDB index (tools/make_gametdb_index.py): lowercase ASCII,
// folded accents, single spaces, alphanumeric only.
std::string BoxArtDownloader::normalizeGameTdbName(const std::string& name) {
    static const char kFold[] = // U+00C0..U+017F
        "aaaaaa ceeeeiiii nooooo  uuuuy  aaaaaa ceeeeiiii nooooo  uuuuy yaaaaaaccccccccdd  eeeeeeeeeegggggggghh  "
        "iiiiiiiii iijjkk llllllll  nnnnnnn  oooooo  rrrrrrsssssssstttt  uuuuuuuuuuuuwwyyyzzzzzzs";
    std::string out;
    out.reserve(name.size());
    for (std::size_t i = 0; i < name.size();) {
        const unsigned char c = static_cast<unsigned char>(name[i]);
        std::uint32_t cp = c;
        std::size_t len = 1;
        if (c >= 0xF0)      { cp = c & 0x07; len = 4; }
        else if (c >= 0xE0) { cp = c & 0x0F; len = 3; }
        else if (c >= 0xC0) { cp = c & 0x1F; len = 2; }
        for (std::size_t k = 1; k < len && i + k < name.size(); ++k) {
            cp = (cp << 6) | (static_cast<unsigned char>(name[i + k]) & 0x3F);
        }
        i += len;
        char ch = ' ';
        if (cp < 128 && std::isalnum(static_cast<int>(cp))) {
            ch = static_cast<char>(std::tolower(static_cast<int>(cp)));
        } else if (cp >= 0xC0 && cp < 0x180) {
            ch = kFold[cp - 0xC0];
        }
        if (ch == ' ' && (out.empty() || out.back() == ' ')) continue;
        out += ch;
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

// Extracts the 5-character Nintendo Switch GameTDB product ID (e.g. "AABPA") from a
// cartridge code such as "LA-H-AABPA-USA", "LA-H-AABPA", or "HAC-P-AABPA".
std::string BoxArtDownloader::extractCartProductCode(const std::string& cartCode) {
    if (cartCode.size() < 5) return {};
    std::string up;
    up.reserve(cartCode.size());
    for (unsigned char c : cartCode) up += static_cast<char>(std::toupper(c));

    // Look for standard prefixes LA-H-, HAC-P-, HAC-A-
    std::string token;
    for (const char* pfx : {"LA-H-", "HAC-P-", "HAC-A-"}) {
        const std::size_t pos = up.find(pfx);
        if (pos != std::string::npos) {
            const std::size_t start = pos + std::strlen(pfx);
            std::size_t end = start;
            while (end < up.size() && std::isalnum(static_cast<unsigned char>(up[end]))) ++end;
            token = up.substr(start, end - start);
            break;
        }
    }
    if (token.empty() && up.size() == 5) {
        bool allAlnum = true;
        for (unsigned char c : up) {
            if (!std::isalnum(c)) { allAlnum = false; break; }
        }
        if (allAlnum) token = up;
    }
    // Retail Switch GameTDB IDs are 5 alphanumeric chars starting with a letter (not fallback hex "0000")
    if (token.size() == 5 && std::isalpha(static_cast<unsigned char>(token[0]))) {
        return token;
    }
    return {};
}

// Libretro Named_Boxarts replaces filesystem-unsafe characters (&*/:`?<>\|") with '_'
std::string BoxArtDownloader::sanitizeLibretroName(const std::string& name) {
    std::string out;
    out.reserve(name.size());
    for (std::size_t i = 0; i < name.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(name[i]);
        // Strip UTF-8 ™ (E2 84 A2) and ® (C2 AE)
        if (c == 0xE2 && i + 2 < name.size() &&
            static_cast<unsigned char>(name[i + 1]) == 0x84 &&
            static_cast<unsigned char>(name[i + 2]) == 0xA2) {
            i += 2;
            continue;
        }
        if (c == 0xC2 && i + 1 < name.size() &&
            static_cast<unsigned char>(name[i + 1]) == 0xAE) {
            i += 1;
            continue;
        }
        if (c == '&' || c == '*' || c == '/' || c == ':' || c == '`' ||
            c == '<' || c == '>' || c == '?' || c == '\\' || c == '|' || c == '"') {
            out += '_';
        } else {
            out += static_cast<char>(c);
        }
    }
    while (!out.empty() && std::isspace(static_cast<unsigned char>(out.front()))) out.erase(out.begin());
    while (!out.empty() && std::isspace(static_cast<unsigned char>(out.back()))) out.pop_back();
    return out;
}

bool BoxArtDownloader::hasLocalVerticalBoxArt(std::uint64_t baseTid) {
    if (baseTid == 0) return false;
    const std::string hex = formatTitleIdHex(baseTid);
    const std::string candidates[] = {
        std::string(kCardsCacheDir) + "/" + hex + ".coverme",
        std::string(kCardsCacheDir) + "/" + hex + ".grid",
        std::string(kCardsCacheDir) + "/" + hex + ".box",
        std::string(kBoxArtCustomDir) + "/" + hex + ".jpg",
        std::string(kBoxArtCustomDir) + "/" + hex + ".png",
    };
    for (const std::string& p : candidates) {
        if (fileLooksNonEmpty(p)) return true;
    }
    return false;
}

void BoxArtDownloader::start(std::function<bool()> ensureNetwork) {
    stop();
    m_ensureNetwork = std::move(ensureNetwork);
    m_steamKey = cards::steamGridDbKey();
    m_stop.store(false, std::memory_order_release);
    m_started = true;
}

void BoxArtDownloader::stop() {
    m_stop.store(true, std::memory_order_release);
    if (m_syncJob.valid()) {
        m_syncJob.wait();
    }
    m_syncRunning = false;
    m_hasQueuedResync = false;
    m_queuedTargets.clear();
    m_attemptedTids.clear();
    m_started = false;
    {
        std::lock_guard<std::mutex> lk(m_completedMu);
        m_completed.clear();
    }
    {
        std::lock_guard<std::mutex> lk(m_hudMu);
        m_hud = {};
        m_hudHoldTimer = 0.f;
        m_hudDirty = false;
    }
}

void BoxArtDownloader::syncForCartridges(const std::vector<cards::Game>& cartridges,
                                         int focusIndex,
                                         bool wifiConnected,
                                         bool forceRecheck) {
    if (!m_started || !wifiConnected || m_stop.load(std::memory_order_acquire) || cartridges.empty()) {
        return;
    }

    const int n = static_cast<int>(cartridges.size());
    const int center = std::clamp(focusIndex, 0, n - 1);

    // Order outward from focusIndex so visible boxes get official covers first!
    std::vector<int> order;
    order.reserve(static_cast<std::size_t>(n));
    order.push_back(center);
    for (int offset = 1; offset < n; ++offset) {
        if (center + offset < n) order.push_back(center + offset);
        if (center - offset >= 0) order.push_back(center - offset);
    }

    if (forceRecheck) {
        m_attemptedTids.clear();
    }

    std::vector<Target> targets;
    std::unordered_set<std::uint64_t> seen;
    for (int idx : order) {
        const cards::Game& g = cartridges[static_cast<std::size_t>(idx)];
        const std::uint64_t tid = resolveBaseTitleId(g);
        if (tid == 0 || !seen.insert(tid).second) continue;
        if (!forceRecheck && m_attemptedTids.find(tid) != m_attemptedTids.end()) continue;
        if (hasLocalVerticalBoxArt(tid)) {
            m_attemptedTids.insert(tid);
            continue;
        }
        targets.push_back(Target{
            g.id,
            tid,
            g.name.empty() ? formatTitleIdHex(tid) : g.name,
            g.xciCartCode,
        });
    }

    if (targets.empty()) return;

    if (m_syncRunning) {
        m_hasQueuedResync = true;
        m_queuedTargets = std::move(targets);
        return;
    }

    for (const auto& t : targets) m_attemptedTids.insert(t.baseTid);
    m_syncRunning = true;
    m_syncJob = std::async(std::launch::async, [this, targets = std::move(targets)]() mutable {
        runSyncJob(std::move(targets));
    });
}

void BoxArtDownloader::updateItemProgress(int idx, float prog01, const std::string& sourceLabel) {
    std::lock_guard<std::mutex> lk(m_hudMu);
    if (idx < 0 || idx >= static_cast<int>(m_hud.items.size())) return;
    auto& item = m_hud.items[static_cast<std::size_t>(idx)];
    const float clamped = std::clamp(prog01, 0.f, 1.f);
    item.progress = clamped;
    item.status = ItemStatus::Downloading;
    item.sourceLabel = sourceLabel;
    const int pct = static_cast<int>(std::lround(clamped * 100.f));
    char buf[48]{};
    if (pct > 0) {
        std::snprintf(buf, sizeof(buf), "%s %d%%", sourceLabel.c_str(), pct);
    } else {
        std::snprintf(buf, sizeof(buf), "%s...", sourceLabel.c_str());
    }
    item.statusText = buf;

    const float finishedCount = static_cast<float>(m_hud.completedCount + m_hud.failedCount);
    m_hud.overallProgress = (m_hud.totalCount > 0)
        ? std::clamp((finishedCount + clamped) / static_cast<float>(m_hud.totalCount), 0.f, 1.f)
        : 0.f;
    m_hudDirty = true;
}

void BoxArtDownloader::runSyncJob(std::vector<Target> targets) {
    pinBoxWorker();
#ifdef __SWITCH__
    if (m_stop.load(std::memory_order_acquire) || targets.empty()) return;
    const bool netOk = m_ensureNetwork ? m_ensureNetwork() : cards::startNetwork();
    if (!netOk) return;

    CURL* curl = curl_easy_init();
    if (!curl) {
        cards::threadDone();
        return;
    }

    {
        std::lock_guard<std::mutex> lk(m_hudMu);
        m_hud.active = true;
        m_hud.visible = true;
        m_hud.finished = false;
        m_hud.totalCount = static_cast<int>(targets.size());
        m_hud.completedCount = 0;
        m_hud.failedCount = 0;
        m_hud.activeIndex = 0;
        m_hud.overallProgress = 0.f;
        m_hud.items.clear();
        m_hud.items.reserve(targets.size());
        for (const auto& t : targets) {
            m_hud.items.push_back(DownloadItem{t.gameId, t.baseTid, t.name, 0.f, ItemStatus::Pending, "", "En cola"});
        }
        m_hudDirty = true;
    }

    for (std::size_t i = 0; i < targets.size(); ++i) {
        if (m_stop.load(std::memory_order_acquire)) break;
        const Target& t = targets[i];
        const int idx = static_cast<int>(i);

        {
            std::lock_guard<std::mutex> lk(m_hudMu);
            m_hud.activeIndex = idx;
            m_hudDirty = true;
        }

        const std::string hex = formatTitleIdHex(t.baseTid);
        std::string imgBytes;
        std::string savedExt;
        bool ok = false;

        // 1. Source 1: GameTDB official Switch retail box covers
        if (!ok && !m_stop.load(std::memory_order_acquire)) {
            updateItemProgress(idx, 0.f, "GameTDB");
            ok = tryDownloadGameTdb(curl, t.name, t.cartCode, m_stop,
                                    [this, idx](float p) { updateItemProgress(idx, p, "GameTDB"); },
                                    imgBytes);
            if (ok) savedExt = ".box";
        }

        // 2. Source 2: Libretro Thumbnails Nintendo Switch Boxarts (no API key)
        if (!ok && !m_stop.load(std::memory_order_acquire)) {
            updateItemProgress(idx, 0.f, "Libretro");
            ok = tryDownloadLibretro(curl, t.name, m_stop,
                                     [this, idx](float p) { updateItemProgress(idx, p, "Libretro"); },
                                     imgBytes);
            if (ok) savedExt = ".box";
        }

        // 3. Source 3: SteamGridDB 600x900 vertical grids (when optional API key is set)
        if (!ok && !m_steamKey.empty() && !m_stop.load(std::memory_order_acquire)) {
            updateItemProgress(idx, 0.f, "SteamGridDB");
            ok = tryDownloadSteamGridDb(curl, t.name, m_steamKey, m_stop,
                                        [this, idx](float p) { updateItemProgress(idx, p, "SteamGridDB"); },
                                        imgBytes);
            if (ok) savedExt = ".grid";
        }

        bool savedOk = false;
        if (ok && !imgBytes.empty() && !savedExt.empty() && !m_stop.load(std::memory_order_acquire)) {
            const std::string dstPath = std::string(kCardsCacheDir) + "/" + hex + savedExt;
            savedOk = writeFileAtomic(dstPath, imgBytes);
        }

        if (savedOk) {
            {
                std::lock_guard<std::mutex> lk(m_completedMu);
                m_completed.push_back(CompletedArt{t.gameId, t.baseTid});
            }
            std::lock_guard<std::mutex> lk(m_hudMu);
            auto& item = m_hud.items[i];
            item.progress = 1.f;
            item.status = ItemStatus::Done;
            item.statusText = "100%";
            ++m_hud.completedCount;
            m_hud.overallProgress = std::clamp(
                static_cast<float>(m_hud.completedCount + m_hud.failedCount) /
                static_cast<float>(std::max(1, m_hud.totalCount)), 0.f, 1.f);
            m_hudDirty = true;
        } else {
            // All sources failed: leave existing synthesized cover untouched!
            std::lock_guard<std::mutex> lk(m_hudMu);
            auto& item = m_hud.items[i];
            item.progress = 1.f;
            item.status = ItemStatus::NotFound;
            item.statusText = "Sin portada";
            ++m_hud.failedCount;
            m_hud.overallProgress = std::clamp(
                static_cast<float>(m_hud.completedCount + m_hud.failedCount) /
                static_cast<float>(std::max(1, m_hud.totalCount)), 0.f, 1.f);
            m_hudDirty = true;
        }
    }

    {
        std::lock_guard<std::mutex> lk(m_hudMu);
        m_hud.active = false;
        m_hud.finished = true;
        m_hud.overallProgress = 1.f;
        m_hudHoldTimer = 1.35f; // Briefly show 100% completion, then smoothly disappear
        m_hudDirty = true;
    }

    curl_easy_cleanup(curl);
    cards::threadDone();
#else
    (void)targets;
#endif
}

bool BoxArtDownloader::update(float dt) {
    bool needsRedraw = false;

    if (m_syncRunning && m_syncJob.valid() &&
        m_syncJob.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        m_syncJob.get();
        m_syncRunning = false;
        if (m_hasQueuedResync && !m_stop.load(std::memory_order_acquire)) {
            m_hasQueuedResync = false;
            auto nextTargets = std::move(m_queuedTargets);
            m_queuedTargets.clear();
            for (const auto& t : nextTargets) m_attemptedTids.insert(t.baseTid);
            m_syncRunning = true;
            m_syncJob = std::async(std::launch::async, [this, nextTargets = std::move(nextTargets)]() mutable {
                runSyncJob(std::move(nextTargets));
            });
        }
    }

    {
        std::lock_guard<std::mutex> lk(m_hudMu);
        if (m_hudDirty) {
            m_hudDirty = false;
            needsRedraw = true;
        }
        if (m_hud.visible) {
            if (m_hud.active) {
                if (m_hud.alpha < 1.f) {
                    m_hud.alpha = std::min(1.f, m_hud.alpha + dt / 0.22f);
                }
                needsRedraw = true;
            } else if (m_hudHoldTimer > 0.f) {
                if (m_hud.alpha < 1.f) {
                    m_hud.alpha = std::min(1.f, m_hud.alpha + dt / 0.20f);
                }
                m_hudHoldTimer = std::max(0.f, m_hudHoldTimer - dt);
                needsRedraw = true;
            } else {
                m_hud.alpha = std::max(0.f, m_hud.alpha - dt / 0.28f);
                needsRedraw = true;
                if (m_hud.alpha <= 0.004f) {
                    m_hud.alpha = 0.f;
                    m_hud.visible = false;
                    m_hud.items.clear();
                }
            }
        }
    }

    return needsRedraw;
}

std::vector<BoxArtDownloader::CompletedArt> BoxArtDownloader::takeCompleted() {
    std::lock_guard<std::mutex> lk(m_completedMu);
    std::vector<CompletedArt> out;
    out.swap(m_completed);
    return out;
}

bool BoxArtDownloader::isHudVisible() const {
    std::lock_guard<std::mutex> lk(m_hudMu);
    return m_hud.visible && (m_hud.active || m_hud.alpha > 0.004f);
}

void BoxArtDownloader::drawDownloadHud(nxui::Renderer& r, nxui::Font* titleFont, nxui::Font* subFont,
                                       float nowSec, float globalAlpha, float topY) const {
    HudState snap;
    {
        std::lock_guard<std::mutex> lk(m_hudMu);
        if (!m_hud.visible || m_hud.alpha <= 0.005f || m_hud.items.empty()) return;
        snap = m_hud;
    }

    const float a = std::clamp(snap.alpha * globalAlpha, 0.f, 1.f);
    if (a <= 0.005f) return;

    constexpr int kMaxVisibleRows = 3;
    const int n = static_cast<int>(snap.items.size());
    const int visRows = std::min(n, kMaxVisibleRows);
    int startRow = 0;
    if (n > visRows) {
        const int anchor = (snap.activeIndex >= 0) ? snap.activeIndex : (n - 1);
        startRow = std::clamp(anchor - 1, 0, n - visRows);
    }

    constexpr float kCardX = 26.f;
    const float slideOff = (1.f - snap.alpha) * -10.f;
    const float cardY = topY + slideOff;
    constexpr float kCardW = 304.f;
    constexpr float kHeaderH = 44.f;
    constexpr float kRowH = 31.f;
    constexpr float kPadB = 9.f;
    const float cardH = kHeaderH + static_cast<float>(visRows) * kRowH + kPadB;

    const nxui::Rect card{kCardX, cardY, kCardW, cardH};
    const nxui::Color bgCol(0.052f, 0.078f, 0.118f, 0.94f * a);
    const nxui::Color borderCol = snap.active
        ? nxui::Color(0.24f, 0.78f, 1.0f, 0.80f * a)
        : nxui::Color(0.28f, 0.90f, 0.56f, 0.80f * a);

    r.drawRoundedRect({card.x - 3.f, card.y - 3.f, card.width + 6.f, card.height + 6.f},
                      nxui::Color(0.08f, 0.68f, 1.0f, (snap.active ? 0.14f : 0.08f) * a), 15.f);
    r.drawRoundedRect(card, bgCol, 12.f);
    r.drawRoundedRectOutline(card, borderCol, 12.f, 1.3f);

    // Compact animated box-download glyph on left of header
    const float icoX = kCardX + 12.f;
    const float icoY = cardY + 8.f;
    const nxui::Color icoCol = snap.active
        ? nxui::Color(0.24f, 0.86f, 1.0f, 0.96f * a)
        : nxui::Color(0.32f, 0.94f, 0.62f, 0.96f * a);
    r.drawRoundedRectOutline({icoX, icoY, 15.f, 20.f}, icoCol, 3.f, 1.5f);
    if (snap.active) {
        const float bob = 1.6f * std::sin(nowSec * 6.0f);
        const float cx = icoX + 7.5f;
        const float cy = icoY + 10.f + bob;
        r.drawLine({cx, cy - 4.5f}, {cx, cy + 3.5f}, icoCol, 1.6f);
        r.drawLine({cx - 3.2f, cy + 0.5f}, {cx, cy + 3.8f}, icoCol, 1.6f);
        r.drawLine({cx + 3.2f, cy + 0.5f}, {cx, cy + 3.8f}, icoCol, 1.6f);
    } else {
        r.drawLine({icoX + 4.f, icoY + 10.5f}, {icoX + 6.8f, icoY + 13.5f}, icoCol, 1.8f);
        r.drawLine({icoX + 6.8f, icoY + 13.5f}, {icoX + 11.5f, icoY + 7.f}, icoCol, 1.8f);
    }

    // Header title + overall live percentage + count (e.g. "45% · 3/8")
    nxui::Font* hdrFont = titleFont ? titleFont : subFont;
    if (hdrFont) {
        const std::string hdrTitle = snap.active
            ? "Descargando portadas"
            : (snap.completedCount > 0 ? "Portadas listas" : "Portadas revisadas");
        const float hdrScale = titleFont ? 0.60f : 0.70f;
        r.drawText(hdrTitle, {kCardX + 34.f, cardY + 7.f}, hdrFont,
                   nxui::Color(0.94f, 0.97f, 1.0f, 0.98f * a), hdrScale);
    }
    if (subFont) {
        const int overallPct = std::clamp(static_cast<int>(std::lround(snap.overallProgress * 100.f)), 0, 100);
        const int doneSum = std::min(snap.completedCount + snap.failedCount, snap.totalCount);
        char pctBuf[32]{};
        std::snprintf(pctBuf, sizeof(pctBuf), "%d%% (%d/%d)", overallPct, doneSum, snap.totalCount);
        const float cScale = 0.62f;
        const nxui::Vec2 csz = subFont->measure(pctBuf);
        r.drawText(pctBuf, {kCardX + kCardW - 12.f - csz.x * cScale, cardY + 9.f}, subFont,
                   snap.active ? nxui::Color(0.46f, 0.88f, 1.0f, 0.98f * a)
                               : nxui::Color(0.36f, 0.94f, 0.62f, 0.98f * a),
                   cScale);
    }

    // Overall progress bar beneath header title
    constexpr float kRowPadX = 12.f;
    const float barW = kCardW - kRowPadX * 2.f;
    const float hdrBarY = cardY + 32.f;
    r.drawRoundedRect({kCardX + kRowPadX, hdrBarY, barW, 4.5f},
                      nxui::Color(0.11f, 0.16f, 0.24f, 0.95f * a), 2.2f);
    if (snap.overallProgress > 0.005f) {
        const float fw = std::clamp(barW * snap.overallProgress, 4.5f, barW);
        r.drawRoundedRect({kCardX + kRowPadX, hdrBarY, fw, 4.5f},
                          snap.active ? nxui::Color(0.20f, 0.80f, 1.0f, 0.98f * a)
                                      : nxui::Color(0.28f, 0.92f, 0.56f, 0.98f * a),
                          2.2f);
    }

    r.drawLine({kCardX + 10.f, cardY + kHeaderH - 2.f},
               {kCardX + kCardW - 10.f, cardY + kHeaderH - 2.f},
               nxui::Color(0.20f, 0.30f, 0.42f, 0.45f * a), 1.f);

    // Individual per-file rows: Game Name + Live Source/Percentage + Progress Bar
    constexpr float kBarH = 5.0f;
    for (int rIdx = 0; rIdx < visRows; ++rIdx) {
        const auto& item = snap.items[static_cast<std::size_t>(startRow + rIdx)];
        const float ry = cardY + kHeaderH + static_cast<float>(rIdx) * kRowH;

        const float nameScale = 0.62f;
        const float statScale = 0.58f;
        if (subFont) {
            const nxui::Vec2 stSz = subFont->measure(item.statusText);
            const float stW = stSz.x * statScale;
            const float maxNameW = std::max(60.f, barW - stW - 8.f);
            const std::string nameFit = fitTextWidth(item.gameName, subFont, nameScale, maxNameW);

            const nxui::Color nameCol = (item.status == ItemStatus::Downloading)
                ? nxui::Color(0.96f, 0.98f, 1.0f, 0.98f * a)
                : nxui::Color(0.76f, 0.82f, 0.88f, 0.92f * a);
            r.drawText(nameFit, {kCardX + kRowPadX, ry + 3.f}, subFont, nameCol, nameScale);

            nxui::Color stCol(0.56f, 0.64f, 0.72f, 0.90f * a);
            if (item.status == ItemStatus::Downloading) stCol = nxui::Color(0.36f, 0.86f, 1.0f, 0.98f * a);
            else if (item.status == ItemStatus::Done)   stCol = nxui::Color(0.34f, 0.94f, 0.60f, 0.96f * a);
            else if (item.status == ItemStatus::NotFound) stCol = nxui::Color(0.72f, 0.76f, 0.82f, 0.86f * a);
            r.drawText(item.statusText, {kCardX + kCardW - kRowPadX - stW, ry + 4.f}, subFont, stCol, statScale);
        }

        const float by = ry + 20.f;
        const float br = kBarH * 0.5f;
        r.drawRoundedRect({kCardX + kRowPadX, by, barW, kBarH},
                          nxui::Color(0.12f, 0.17f, 0.24f, 0.95f * a), br);

        const float prog = std::clamp(item.progress, 0.f, 1.f);
        if (item.status == ItemStatus::Downloading && prog < 0.04f) {
            const float pulseW = barW * 0.24f;
            const float travel = barW - pulseW;
            const float px = kCardX + kRowPadX + travel * (0.5f + 0.5f * std::sin(nowSec * 4.5f));
            r.drawRoundedRect({px, by, pulseW, kBarH},
                              nxui::Color(0.20f, 0.78f, 1.0f, 0.82f * a), br);
        } else if (prog > 0.005f) {
            const float fw = std::clamp(barW * prog, kBarH, barW);
            nxui::Color fillCol(0.18f, 0.78f, 1.0f, 0.98f * a);
            if (item.status == ItemStatus::Done)         fillCol = nxui::Color(0.28f, 0.92f, 0.56f, 0.98f * a);
            else if (item.status == ItemStatus::NotFound) fillCol = nxui::Color(0.45f, 0.52f, 0.62f, 0.78f * a);
            r.drawRoundedRect({kCardX + kRowPadX, by, fw, kBarH}, fillCol, br);
        }
    }
}

} // namespace xciflow
