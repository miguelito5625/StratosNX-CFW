#include "JingleManager.hpp"

#include <nxui/core/ThreadPool.hpp>

#ifdef __SWITCH__
#include <curl/curl.h>
#include <switch.h>
#include <tremor/ivorbisfile.h>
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

namespace xciflow {
namespace {

constexpr const char* kJinglesDir      = "sdmc:/config/vgc_cache/jingles";
constexpr const char* kManifestPath    = "sdmc:/config/vgc_cache/jingles/manifest.tsv";
constexpr const char* kManifestTmpPath = "sdmc:/config/vgc_cache/jingles/manifest.tsv.tmp";
constexpr const char* kRemoteBaseUrl   = "https://raw.githubusercontent.com/miguelito5625/StratosNX-CFW/master/jinglesgames/";
constexpr const char* kRemoteCatalog   = "https://raw.githubusercontent.com/miguelito5625/StratosNX-CFW/master/jinglesgames/catalog.json";
constexpr const char* kCertsDir        = "sdmc:/switch/SwitchU/cards/certs/";

constexpr std::size_t kMaxCatalogBytes = 512u * 1024u;
constexpr std::size_t kMaxJingleBytes  = 512u * 1024u;
constexpr std::size_t kMaxDecodedFrames = 44100u * 5u; // Safety cap: 5.0 seconds max

constexpr const char* kRootCertFiles[] = {
    "gts-root-r4.pem",
    "gts-root-r1.pem",
    "isrg-root-x1.pem",
    "isrg-root-x2.pem",
    "gts-root-r3.pem",
    "globalsign-root-r3.pem",
};

void pinBgWorker() {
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

std::string toLowerHex(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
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

// ---------------------------------------------------------------------------
// Compact self-contained SHA-256 (FIPS 180-4) for verifying cached & downloaded .ogg files
// ---------------------------------------------------------------------------
class Sha256 {
public:
    Sha256() { reset(); }

    void reset() {
        m_state = {0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
                   0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u};
        m_bitLen = 0;
        m_bufLen = 0;
    }

    void update(const std::uint8_t* data, std::size_t len) {
        for (std::size_t i = 0; i < len; ++i) {
            m_buf[m_bufLen++] = data[i];
            if (m_bufLen == 64) {
                transform(m_buf.data());
                m_bitLen += 512;
                m_bufLen = 0;
            }
        }
    }

    std::string finalHex() {
        const std::uint64_t totalBits = m_bitLen + static_cast<std::uint64_t>(m_bufLen) * 8ULL;
        m_buf[m_bufLen++] = 0x80u;
        if (m_bufLen > 56) {
            while (m_bufLen < 64) m_buf[m_bufLen++] = 0;
            transform(m_buf.data());
            m_bufLen = 0;
        }
        while (m_bufLen < 56) m_buf[m_bufLen++] = 0;
        for (int i = 7; i >= 0; --i) {
            m_buf[m_bufLen++] = static_cast<std::uint8_t>((totalBits >> (i * 8)) & 0xFFu);
        }
        transform(m_buf.data());

        static constexpr char kHex[] = "0123456789abcdef";
        std::string out(64, '0');
        for (int i = 0; i < 8; ++i) {
            for (int j = 0; j < 8; ++j) {
                out[static_cast<std::size_t>(i * 8 + j)] = kHex[(m_state[static_cast<std::size_t>(i)] >> ((7 - j) * 4)) & 0xFu];
            }
        }
        return out;
    }

private:
    static inline std::uint32_t rotr(std::uint32_t x, std::uint32_t n) {
        return (x >> n) | (x << (32u - n));
    }

    void transform(const std::uint8_t block[64]) {
        static constexpr std::uint32_t k[64] = {
            0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
            0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
            0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
            0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
            0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
            0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
            0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
            0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u
        };
        std::uint32_t w[64]{};
        for (int i = 0; i < 16; ++i) {
            w[i] = (static_cast<std::uint32_t>(block[i * 4 + 0]) << 24) |
                   (static_cast<std::uint32_t>(block[i * 4 + 1]) << 16) |
                   (static_cast<std::uint32_t>(block[i * 4 + 2]) << 8)  |
                   (static_cast<std::uint32_t>(block[i * 4 + 3]));
        }
        for (int i = 16; i < 64; ++i) {
            const std::uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
            const std::uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        std::uint32_t a = m_state[0], b = m_state[1], c = m_state[2], d = m_state[3];
        std::uint32_t e = m_state[4], f = m_state[5], g = m_state[6], h = m_state[7];
        for (int i = 0; i < 64; ++i) {
            const std::uint32_t S1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
            const std::uint32_t ch = (e & f) ^ ((~e) & g);
            const std::uint32_t temp1 = h + S1 + ch + k[i] + w[i];
            const std::uint32_t S0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
            const std::uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            const std::uint32_t temp2 = S0 + maj;
            h = g; g = f; f = e; e = d + temp1;
            d = c; c = b; b = a; a = temp1 + temp2;
        }
        m_state[0] += a; m_state[1] += b; m_state[2] += c; m_state[3] += d;
        m_state[4] += e; m_state[5] += f; m_state[6] += g; m_state[7] += h;
    }

    std::array<std::uint32_t, 8> m_state{};
    std::array<std::uint8_t, 64> m_buf{};
    std::uint64_t m_bitLen = 0;
    std::size_t m_bufLen = 0;
};

struct LocalFileCheck {
    bool exists = false;
    bool validOgg = false;
    std::size_t size = 0;
    std::string sha256;
};

LocalFileCheck inspectLocalOgg(const std::string& path, bool needHash) {
    LocalFileCheck out{};
    struct stat st{};
    if (stat(path.c_str(), &st) != 0 || st.st_size <= 0) return out;
    out.exists = true;
    out.size = static_cast<std::size_t>(st.st_size);

    std::ifstream in(path, std::ios::binary);
    if (!in) return out;
    std::uint8_t hdr[4]{};
    in.read(reinterpret_cast<char*>(hdr), 4);
    if (in.gcount() != 4 || std::memcmp(hdr, "OggS", 4) != 0) return out;
    out.validOgg = true;

    if (needHash) {
        Sha256 sha;
        sha.update(hdr, 4);
        std::uint8_t buf[8192];
        while (in) {
            in.read(reinterpret_cast<char*>(buf), sizeof(buf));
            const auto rd = in.gcount();
            if (rd > 0) sha.update(buf, static_cast<std::size_t>(rd));
        }
        out.sha256 = sha.finalHex();
    }
    return out;
}

struct ManifestEntry {
    std::size_t size = 0;
    std::string sha256;
};

std::unordered_map<std::string, ManifestEntry> loadManifest() {
    std::unordered_map<std::string, ManifestEntry> m;
    std::ifstream in(kManifestPath);
    if (!in) return m;
    std::string line;
    while (std::getline(in, line)) {
        if (line.empty() || line[0] == '#') continue;
        const auto p1 = line.find('|');
        if (p1 == std::string::npos) continue;
        const auto p2 = line.find('|', p1 + 1);
        if (p2 == std::string::npos) continue;
        std::string tid = line.substr(0, p1);
        const std::size_t sz = static_cast<std::size_t>(std::strtoull(line.substr(p1 + 1, p2 - p1 - 1).c_str(), nullptr, 10));
        std::string sha = line.substr(p2 + 1);
        while (!sha.empty() && (sha.back() == '\r' || sha.back() == '\n' || sha.back() == ' ')) sha.pop_back();
        if (tid.size() == 16 && sha.size() == 64) {
            m[tid] = ManifestEntry{sz, toLowerHex(sha)};
        }
    }
    return m;
}

void saveManifestAtomic(const std::unordered_map<std::string, ManifestEntry>& m) {
    std::error_code ec;
    std::filesystem::create_directories(kJinglesDir, ec);
    {
        std::ofstream out(kManifestTmpPath, std::ios::binary | std::ios::trunc);
        if (!out) return;
        for (const auto& [tid, e] : m) {
            out << tid << '|' << e.size << '|' << e.sha256 << '\n';
        }
        out.flush();
        if (!out.good()) {
            out.close();
            std::remove(kManifestTmpPath);
            return;
        }
    }
    std::remove(kManifestPath);
    std::rename(kManifestTmpPath, kManifestPath);
}

#ifdef __SWITCH__
struct MemOggStream {
    const std::uint8_t* data = nullptr;
    std::size_t size = 0;
    std::size_t pos = 0;
};

std::size_t memOggRead(void* ptr, std::size_t size, std::size_t nmemb, void* ds) {
    auto* s = static_cast<MemOggStream*>(ds);
    const std::size_t req = size * nmemb;
    if (!s || req == 0 || s->pos >= s->size) return 0;
    const std::size_t avail = s->size - s->pos;
    const std::size_t n = std::min(req, avail);
    std::memcpy(ptr, s->data + s->pos, n);
    s->pos += n;
    return n / size;
}

int memOggSeek(void* ds, ogg_int64_t offset, int whence) {
    auto* s = static_cast<MemOggStream*>(ds);
    if (!s) return -1;
    ogg_int64_t next = 0;
    if (whence == SEEK_SET) next = offset;
    else if (whence == SEEK_CUR) next = static_cast<ogg_int64_t>(s->pos) + offset;
    else if (whence == SEEK_END) next = static_cast<ogg_int64_t>(s->size) + offset;
    else return -1;
    if (next < 0 || static_cast<std::size_t>(next) > s->size) return -1;
    s->pos = static_cast<std::size_t>(next);
    return 0;
}

long memOggTell(void* ds) {
    auto* s = static_cast<MemOggStream*>(ds);
    return s ? static_cast<long>(s->pos) : -1;
}

bool isCertRefusedCode(CURLcode rc) {
    return rc == CURLE_PEER_FAILED_VERIFICATION ||
           rc == CURLE_SSL_CONNECT_ERROR ||
           rc == CURLE_SSL_ISSUER_ERROR ||
           rc == CURLE_SSL_INVALIDCERTSTATUS ||
           rc == CURLE_SSL_CACERT_BADFILE;
}

struct CurlTlsState {
    std::string cachedCert;
    bool insecureFallback = false;
};

struct CurlMemBuf {
    std::string data;
    std::size_t maxBytes = kMaxCatalogBytes;
};

std::size_t curlWriteStrCb(char* ptr, std::size_t size, std::size_t nmemb, void* ud) {
    auto* b = static_cast<CurlMemBuf*>(ud);
    const std::size_t add = size * nmemb;
    if (!b || add == 0) return add;
    if (b->data.size() + add > b->maxBytes) return 0;
    b->data.append(ptr, add);
    return add;
}

struct CurlFileSink {
    FILE* fp = nullptr;
    Sha256 sha;
    std::size_t bytes = 0;
    std::size_t maxBytes = kMaxJingleBytes;
    std::uint8_t header[4]{};
    std::size_t headerLen = 0;
};

std::size_t curlWriteFileCb(char* ptr, std::size_t size, std::size_t nmemb, void* ud) {
    auto* sink = static_cast<CurlFileSink*>(ud);
    const std::size_t add = size * nmemb;
    if (!sink || !sink->fp || add == 0) return add;
    if (sink->bytes + add > sink->maxBytes) return 0;
    if (std::fwrite(ptr, 1, add, sink->fp) != add) return 0;
    sink->sha.update(reinterpret_cast<const std::uint8_t*>(ptr), add);
    if (sink->headerLen < 4) {
        const std::size_t take = std::min<std::size_t>(4 - sink->headerLen, add);
        std::memcpy(sink->header + sink->headerLen, ptr, take);
        sink->headerLen += take;
    }
    sink->bytes += add;
    return add;
}

struct CurlProgressCtx {
    const std::atomic<bool>* stop = nullptr;
    std::mutex* hudMu = nullptr;
    JingleManager::DownloadHudState* hud = nullptr;
    bool* hudDirty = nullptr;
    int itemIdx = -1;
    std::size_t expectedSize = 0;
    int lastPct = -1;
};

int curlXferCb(void* clientp, curl_off_t dltotal, curl_off_t dlnow, curl_off_t, curl_off_t) {
    auto* ctx = static_cast<CurlProgressCtx*>(clientp);
    if (!ctx) return 0;
    if (ctx->stop && ctx->stop->load(std::memory_order_acquire)) return 1;
    if (ctx->hudMu && ctx->hud && ctx->itemIdx >= 0) {
        const double total = (dltotal > 0) ? static_cast<double>(dltotal)
                                           : static_cast<double>(ctx->expectedSize);
        if (total > 0.0 && dlnow >= 0) {
            const float prog = std::clamp(static_cast<float>(static_cast<double>(dlnow) / total), 0.f, 0.99f);
            const int pct = static_cast<int>(prog * 100.f);
            if (pct != ctx->lastPct) {
                ctx->lastPct = pct;
                char buf[32]{};
                std::snprintf(buf, sizeof(buf), "%d%%", pct);
                std::lock_guard<std::mutex> lk(*ctx->hudMu);
                if (ctx->itemIdx < static_cast<int>(ctx->hud->items.size())) {
                    ctx->hud->items[static_cast<std::size_t>(ctx->itemIdx)].progress = prog;
                    ctx->hud->items[static_cast<std::size_t>(ctx->itemIdx)].statusText = buf;
                    if (ctx->hudDirty) *ctx->hudDirty = true;
                }
            }
        }
    }
    return 0;
}

void applyTlsOptions(CURL* curl, const CurlTlsState& tls) {
    if (tls.insecureFallback) {
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
    } else if (!tls.cachedCert.empty()) {
        curl_easy_setopt(curl, CURLOPT_CAINFO, tls.cachedCert.c_str());
    }
}

CURLcode performWithTlsFallback(CURL* curl, CurlTlsState& tls,
                                const std::atomic<bool>& stop,
                                const std::function<void()>& resetSink) {
    applyTlsOptions(curl, tls);
    CURLcode rc = curl_easy_perform(curl);
    if (rc != CURLE_OK && isCertRefusedCode(rc) && !tls.insecureFallback &&
        !stop.load(std::memory_order_acquire)) {
        bool resolved = false;
        struct stat st{};
        for (const char* certName : kRootCertFiles) {
            if (stop.load(std::memory_order_acquire)) break;
            const std::string cpath = std::string(kCertsDir) + certName;
            if (stat(cpath.c_str(), &st) != 0) continue;
            resetSink();
            curl_easy_setopt(curl, CURLOPT_CAINFO, cpath.c_str());
            rc = curl_easy_perform(curl);
            if (rc == CURLE_OK) {
                tls.cachedCert = cpath;
                resolved = true;
                break;
            }
            if (!isCertRefusedCode(rc)) break;
        }
        if (!resolved && isCertRefusedCode(rc) && !stop.load(std::memory_order_acquire)) {
            resetSink();
            curl_easy_setopt(curl, CURLOPT_CAINFO, nullptr);
            curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
            curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
            rc = curl_easy_perform(curl);
            if (rc == CURLE_OK) {
                tls.insecureFallback = true;
            }
        }
    }
    return rc;
}
#endif // __SWITCH__

} // namespace

JingleManager::~JingleManager() {
    m_stop.store(true, std::memory_order_release);
    m_decodeCv.notify_all();
    if (m_decodeThread.joinable()) m_decodeThread.join();
    if (m_syncJob.valid()) m_syncJob.wait();
}

std::uint64_t JingleManager::resolveBaseTitleId(const cards::Game& g) {
    if (g.isXci()) {
        if (isValidSwitchTitleId(g.xciTitleId)) {
            return g.xciTitleId & ~0xFFFULL;
        }
        const std::uint64_t parsed = extractTitleIdFromPath(g.xciPath);
        if (parsed != 0) return parsed;
    }
    if (isValidSwitchTitleId(g.id)) {
        return g.id & ~0xFFFULL;
    }
    return 0;
}

std::string JingleManager::formatTitleIdHex(std::uint64_t baseTid) {
    char buf[17]{};
    std::snprintf(buf, sizeof(buf), "%016llX", static_cast<unsigned long long>(baseTid & ~0xFFFULL));
    return buf;
}

void JingleManager::start(std::function<bool()> ensureNetwork) {
    if (m_started) return;
    m_ensureNetwork = std::move(ensureNetwork);
    m_stop.store(false, std::memory_order_release);
    m_started = true;
    m_decodeThread = std::thread([this]() { decodeLoop(); });
}

void JingleManager::stop(cards::Audio& audio) {
    m_stop.store(true, std::memory_order_release);
    stopPlayback(audio);
    m_decodeCv.notify_all();
    if (m_decodeThread.joinable()) m_decodeThread.join();
    if (m_syncJob.valid()) m_syncJob.wait();
    m_syncRunning = false;
    m_started = false;
    {
        std::lock_guard<std::mutex> lk(m_cacheMu);
        m_lru.clear();
        m_knownMissing.clear();
    }
    {
        std::lock_guard<std::mutex> lk(m_readyMu);
        m_readyPcm.reset();
        m_readyGen = 0;
    }
}

void JingleManager::setEnabled(bool enabled, cards::Audio& audio) {
    m_enabled.store(enabled, std::memory_order_release);
    if (!enabled) {
        {
            std::lock_guard<std::mutex> lk(m_decodeMu);
            m_hasDecodeReq = false;
        }
        stopPlayback(audio);
    }
}

void JingleManager::stopPlayback(cards::Audio& audio) {
    m_playGen.fetch_add(1, std::memory_order_acq_rel);
    audio.stopJingle();
    {
        std::lock_guard<std::mutex> lk(m_readyMu);
        m_readyPcm.reset();
    }
}

void JingleManager::onNavigateToCartridge(std::uint64_t baseTid, cards::Audio& audio) {
    // Always halt any currently playing game jingle immediately to prevent overlap.
    const std::uint64_t gen = m_playGen.fetch_add(1, std::memory_order_acq_rel) + 1;
    audio.stopJingle();
    {
        std::lock_guard<std::mutex> lk(m_readyMu);
        m_readyPcm.reset();
    }

    if (!m_enabled.load(std::memory_order_acquire)) {
        std::lock_guard<std::mutex> lk(m_decodeMu);
        m_hasDecodeReq = false;
        return;
    }

    baseTid &= ~0xFFFULL;
    if (baseTid == 0 || !m_started) return;

    // 1. Fast path: check bounded RAM LRU cache (0 ms SD I/O)
    {
        std::lock_guard<std::mutex> lk(m_cacheMu);
        for (auto it = m_lru.begin(); it != m_lru.end(); ++it) {
            if (it->tid == baseTid) {
                auto pcm = it->pcm;
                if (it != m_lru.begin()) {
                    LruEntry entry = std::move(*it);
                    m_lru.erase(it);
                    m_lru.push_front(std::move(entry));
                }
                if (audio.isOpen()) {
                    audio.playJinglePcm(std::move(pcm));
                } else {
                    std::lock_guard<std::mutex> rlk(m_readyMu);
                    m_readyGen = gen;
                    m_readyPcm = std::move(pcm);
                }
                return;
            }
        }
        if (m_knownMissing.find(baseTid) != m_knownMissing.end()) {
            return;
        }
    }

    // 2. Async decode path on background thread (never blocks UI/navigation)
    {
        std::lock_guard<std::mutex> lk(m_decodeMu);
        m_wantTid = baseTid;
        m_wantGen = gen;
        m_hasDecodeReq = true;
    }
    m_decodeCv.notify_one();
}

std::shared_ptr<std::vector<std::uint8_t>> JingleManager::decodeOggToPcm44100(const std::string& path) {
#ifdef __SWITCH__
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in) return nullptr;
    const auto sz = in.tellg();
    if (sz < 64 || static_cast<std::size_t>(sz) > kMaxJingleBytes) return nullptr;
    std::vector<std::uint8_t> raw(static_cast<std::size_t>(sz));
    in.seekg(0);
    in.read(reinterpret_cast<char*>(raw.data()), sz);
    if (in.gcount() != sz || std::memcmp(raw.data(), "OggS", 4) != 0) return nullptr;

    MemOggStream mem{raw.data(), raw.size(), 0};
    ov_callbacks cbs{};
    cbs.read_func  = memOggRead;
    cbs.seek_func  = memOggSeek;
    cbs.close_func = nullptr;
    cbs.tell_func  = memOggTell;

    OggVorbis_File vf{};
    if (ov_open_callbacks(&mem, &vf, nullptr, 0, cbs) != 0) {
        return nullptr;
    }

    vorbis_info* vi = ov_info(&vf, -1);
    if (!vi || vi->channels <= 0 || vi->rate <= 0) {
        ov_clear(&vf);
        return nullptr;
    }

    const int srcCh = vi->channels;
    const long srcRate = vi->rate;

    std::vector<std::int16_t> rawSamples;
    const ogg_int64_t estFrames = ov_pcm_total(&vf, -1);
    if (estFrames > 0 && static_cast<std::size_t>(estFrames) <= kMaxDecodedFrames) {
        rawSamples.reserve(static_cast<std::size_t>(estFrames) * static_cast<std::size_t>(srcCh));
    }

    char chunk[8192];
    int section = 0;
    const std::size_t maxSrcSamples = kMaxDecodedFrames * static_cast<std::size_t>(srcCh);
    while (rawSamples.size() < maxSrcSamples) {
        const long ret = ov_read(&vf, chunk, sizeof(chunk), &section);
        if (ret == 0) break;
        if (ret < 0) continue; // Recoverable hole
        const std::size_t nSamp = static_cast<std::size_t>(ret) / sizeof(std::int16_t);
        const auto* s16 = reinterpret_cast<const std::int16_t*>(chunk);
        rawSamples.insert(rawSamples.end(), s16, s16 + nSamp);
    }
    ov_clear(&vf);

    const std::size_t srcFrames = rawSamples.size() / static_cast<std::size_t>(srcCh);
    if (srcFrames < 64) return nullptr;

    // Fast path: already 44100 Hz stereo (all jinglesgames/*.ogg match 1:1!)
    if (srcRate == 44100 && srcCh == 2) {
        const std::size_t bytes = srcFrames * 2u * sizeof(std::int16_t);
        auto pcm = std::make_shared<std::vector<std::uint8_t>>(bytes);
        std::memcpy(pcm->data(), rawSamples.data(), bytes);
        return pcm;
    }

    // Fallback linear resample / mono->stereo conversion to 44100 Hz stereo Int16
    const double ratio = static_cast<double>(srcRate) / 44100.0;
    const std::size_t dstFrames = std::min<std::size_t>(
        kMaxDecodedFrames,
        std::max<std::size_t>(1, static_cast<std::size_t>(static_cast<double>(srcFrames) / ratio)));
    auto pcm = std::make_shared<std::vector<std::uint8_t>>(dstFrames * 2u * sizeof(std::int16_t));
    auto* dst = reinterpret_cast<std::int16_t*>(pcm->data());
    for (std::size_t i = 0; i < dstFrames; ++i) {
        const double sp = static_cast<double>(i) * ratio;
        const std::size_t i0 = std::min<std::size_t>(static_cast<std::size_t>(sp), srcFrames - 1);
        const std::size_t i1 = std::min<std::size_t>(i0 + 1, srcFrames - 1);
        const float frac = static_cast<float>(sp - static_cast<double>(i0));
        auto sampleAt = [&](std::size_t f, int ch) -> float {
            const int c = (srcCh == 1) ? 0 : ch;
            return static_cast<float>(rawSamples[f * static_cast<std::size_t>(srcCh) + static_cast<std::size_t>(c)]);
        };
        const float l = sampleAt(i0, 0) + (sampleAt(i1, 0) - sampleAt(i0, 0)) * frac;
        const float r = sampleAt(i0, 1) + (sampleAt(i1, 1) - sampleAt(i0, 1)) * frac;
        dst[i * 2 + 0] = static_cast<std::int16_t>(std::clamp(l, -32768.f, 32767.f));
        dst[i * 2 + 1] = static_cast<std::int16_t>(std::clamp(r, -32768.f, 32767.f));
    }
    return pcm;
#else
    (void)path;
    return nullptr;
#endif
}

void JingleManager::decodeLoop() {
    pinBgWorker();
    while (true) {
        std::uint64_t tid = 0;
        std::uint64_t gen = 0;
        {
            std::unique_lock<std::mutex> lk(m_decodeMu);
            m_decodeCv.wait(lk, [this]() {
                return m_stop.load(std::memory_order_acquire) || m_hasDecodeReq;
            });
            if (m_stop.load(std::memory_order_acquire)) break;
            tid = m_wantTid;
            gen = m_wantGen;
            m_hasDecodeReq = false;
        }

        // Skip stale request immediately if user already moved on or disabled sounds
        if (!m_enabled.load(std::memory_order_acquire) ||
            gen != m_playGen.load(std::memory_order_acquire)) {
            continue;
        }

        const std::string oggPath = std::string(kJinglesDir) + "/" + formatTitleIdHex(tid) + ".ogg";
        struct stat st{};
        if (stat(oggPath.c_str(), &st) != 0) {
            std::lock_guard<std::mutex> lk(m_cacheMu);
            m_knownMissing.insert(tid);
            continue;
        }

        auto pcm = decodeOggToPcm44100(oggPath);
        if (!pcm || pcm->empty()) {
            continue;
        }

        // Cache in bounded RAM LRU
        {
            std::lock_guard<std::mutex> lk(m_cacheMu);
            m_knownMissing.erase(tid);
            for (auto it = m_lru.begin(); it != m_lru.end(); ++it) {
                if (it->tid == tid) {
                    m_lru.erase(it);
                    break;
                }
            }
            m_lru.push_front(LruEntry{tid, pcm});
            while (m_lru.size() > kMaxLruEntries) {
                m_lru.pop_back();
            }
        }

        // Deliver only if still enabled and still the current navigation target
        if (m_enabled.load(std::memory_order_acquire) &&
            gen == m_playGen.load(std::memory_order_acquire)) {
            std::lock_guard<std::mutex> lk(m_readyMu);
            if (m_enabled.load(std::memory_order_acquire) &&
                gen == m_playGen.load(std::memory_order_acquire)) {
                m_readyGen = gen;
                m_readyPcm = std::move(pcm);
            }
        }
    }
}

void JingleManager::syncForCartridges(const std::vector<cards::Game>& cartridges,
                                      bool wifiConnected,
                                      bool forceRecheck) {
    if (!m_enabled.load(std::memory_order_acquire) || !wifiConnected ||
        m_stop.load(std::memory_order_acquire) || cartridges.empty()) {
        return;
    }

    std::vector<CartTarget> targets;
    std::unordered_set<std::uint64_t> seen;
    targets.reserve(cartridges.size());
    for (const auto& g : cartridges) {
        const std::uint64_t tid = resolveBaseTitleId(g);
        if (tid == 0 || !seen.insert(tid).second) continue;
        targets.push_back(CartTarget{tid, g.name.empty() ? formatTitleIdHex(tid) : g.name});
    }
    if (targets.empty()) return;

    bool hasNewTid = forceRecheck || !m_completedInitialSync;
    if (!hasNewTid) {
        for (const auto& t : targets) {
            if (m_syncedTids.find(t.tid) == m_syncedTids.end()) {
                hasNewTid = true;
                break;
            }
        }
    }
    if (!hasNewTid) return;

    if (m_syncRunning) {
        m_hasQueuedResync = true;
        m_queuedResyncTargets = std::move(targets);
        return;
    }

    for (const auto& t : targets) m_syncedTids.insert(t.tid);
    m_syncRunning = true;
    m_syncJob = std::async(std::launch::async, [this, targets = std::move(targets)]() mutable {
        runSyncJob(std::move(targets));
    });
}

void JingleManager::runSyncJob(std::vector<CartTarget> targets) {
    pinBgWorker();
#ifdef __SWITCH__
    if (m_stop.load(std::memory_order_acquire) || targets.empty()) return;
    const bool netOk = m_ensureNetwork ? m_ensureNetwork() : cards::startNetwork();
    if (!netOk) return;

    CURL* curl = curl_easy_init();
    if (!curl) {
        cards::threadDone();
        return;
    }

    CurlTlsState tls{};

    // 1. Fetch remote catalog.json once to discover available TitleIDs, expected sizes, and SHA-256 hashes
    CurlMemBuf catBuf{};
    catBuf.maxBytes = kMaxCatalogBytes;
    CurlProgressCtx catProg{};
    catProg.stop = &m_stop;

    curl_easy_reset(curl);
    curl_easy_setopt(curl, CURLOPT_URL, kRemoteCatalog);
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "StratosNX-XCIFlow");
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 6L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 15L);
    curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "");
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, curlWriteStrCb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &catBuf);
    curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, curlXferCb);
    curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &catProg);

    const CURLcode catRc = performWithTlsFallback(curl, tls, m_stop, [&]() { catBuf.data.clear(); });
    long catHttp = 0;
    if (catRc == CURLE_OK) curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &catHttp);

    if (catRc != CURLE_OK || catHttp != 200 || catBuf.data.empty() || m_stop.load(std::memory_order_acquire)) {
        curl_easy_cleanup(curl);
        cards::threadDone();
        return;
    }

    const auto catalogJson = nlohmann::json::parse(catBuf.data, nullptr, false);
    if (!catalogJson.is_object()) {
        curl_easy_cleanup(curl);
        cards::threadDone();
        return;
    }

    // 2. Compare user's SD + USB cartridges against remote catalog and local SD cache
    struct DownloadTask {
        std::uint64_t tid = 0;
        std::string tidHex;
        std::string gameName;
        std::string remoteFile;
        std::size_t expectedSize = 0;
        std::string expectedSha;
    };

    auto manifest = loadManifest();
    bool manifestDirty = false;
    std::vector<DownloadTask> queue;

    for (const auto& t : targets) {
        if (m_stop.load(std::memory_order_acquire)) break;
        const std::string tidHex = formatTitleIdHex(t.tid);
        if (!catalogJson.contains(tidHex) || !catalogJson[tidHex].is_object()) continue;

        const auto& entry = catalogJson[tidHex];
        const std::string remoteFile = entry.value("file", tidHex + ".ogg");
        const std::size_t remoteSize = static_cast<std::size_t>(entry.value("size_bytes", 0));
        const std::string remoteSha  = toLowerHex(entry.value("sha256", std::string{}));
        if (remoteFile.empty()) continue;

        const std::string localPath = std::string(kJinglesDir) + "/" + tidHex + ".ogg";
        bool upToDate = false;

        auto mit = manifest.find(tidHex);
        if (mit != manifest.end() && !remoteSha.empty() && mit->second.sha256 == remoteSha &&
            (remoteSize == 0 || mit->second.size == remoteSize)) {
            const LocalFileCheck chk = inspectLocalOgg(localPath, /*needHash=*/false);
            if (chk.exists && chk.validOgg && (remoteSize == 0 || chk.size == remoteSize)) {
                upToDate = true;
            }
        } else {
            const LocalFileCheck chk = inspectLocalOgg(localPath, /*needHash=*/!remoteSha.empty());
            if (chk.exists && chk.validOgg && (remoteSize == 0 || chk.size == remoteSize) &&
                (remoteSha.empty() || chk.sha256 == remoteSha)) {
                upToDate = true;
                if (!remoteSha.empty()) {
                    manifest[tidHex] = ManifestEntry{chk.size, chk.sha256};
                    manifestDirty = true;
                }
            }
        }

        if (!upToDate) {
            queue.push_back(DownloadTask{t.tid, tidHex, t.name, remoteFile, remoteSize, remoteSha});
        }
    }

    if (queue.empty() || m_stop.load(std::memory_order_acquire)) {
        if (manifestDirty && !m_stop.load(std::memory_order_acquire)) {
            saveManifestAtomic(manifest);
        }
        curl_easy_cleanup(curl);
        cards::threadDone();
        return;
    }

    // 3. Publish download queue to top-left HUD
    {
        std::error_code ec;
        std::filesystem::create_directories(kJinglesDir, ec);
    }
    {
        std::lock_guard<std::mutex> lk(m_hudMu);
        m_hud.active = true;
        m_hud.visible = true;
        m_hud.finished = false;
        m_hud.totalCount = static_cast<int>(queue.size());
        m_hud.completedCount = 0;
        m_hud.errorCount = 0;
        m_hud.activeIndex = 0;
        m_hud.items.clear();
        m_hud.items.reserve(queue.size());
        for (const auto& q : queue) {
            m_hud.items.push_back(DownloadItem{q.tid, q.gameName, 0.f, ItemStatus::Pending, "En cola"});
        }
        m_hudHoldTimer = 0.f;
        m_hudDirty = true;
    }

    // 4. Download each missing/outdated .ogg atomically via .part file
    for (std::size_t i = 0; i < queue.size(); ++i) {
        if (m_stop.load(std::memory_order_acquire)) break;
        const auto& task = queue[i];
        const std::string finalPath = std::string(kJinglesDir) + "/" + task.tidHex + ".ogg";
        const std::string partPath  = finalPath + ".part";
        const std::string url       = std::string(kRemoteBaseUrl) + task.remoteFile;

        {
            std::lock_guard<std::mutex> lk(m_hudMu);
            m_hud.activeIndex = static_cast<int>(i);
            m_hud.items[i].status = ItemStatus::Downloading;
            m_hud.items[i].progress = 0.f;
            m_hud.items[i].statusText = "0%";
            m_hudDirty = true;
        }

        CurlFileSink sink{};
        sink.maxBytes = kMaxJingleBytes;
        auto openFreshPart = [&]() -> bool {
            if (sink.fp) {
                std::fclose(sink.fp);
                sink.fp = nullptr;
            }
            std::remove(partPath.c_str());
            sink.sha.reset();
            sink.bytes = 0;
            sink.headerLen = 0;
            sink.fp = std::fopen(partPath.c_str(), "wb");
            return sink.fp != nullptr;
        };

        bool ok = false;
        const char* errLabel = "Error de conexion";

        if (openFreshPart()) {
            CurlProgressCtx pctx{};
            pctx.stop = &m_stop;
            pctx.hudMu = &m_hudMu;
            pctx.hud = &m_hud;
            pctx.hudDirty = &m_hudDirty;
            pctx.itemIdx = static_cast<int>(i);
            pctx.expectedSize = task.expectedSize;

            curl_easy_reset(curl);
            curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
            curl_easy_setopt(curl, CURLOPT_USERAGENT, "StratosNX-XCIFlow");
            curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
            curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
            curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 6L);
            curl_easy_setopt(curl, CURLOPT_TIMEOUT, 20L);
            curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, curlWriteFileCb);
            curl_easy_setopt(curl, CURLOPT_WRITEDATA, &sink);
            curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
            curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, curlXferCb);
            curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &pctx);

            const CURLcode rc = performWithTlsFallback(curl, tls, m_stop, [&]() { openFreshPart(); });
            long http = 0;
            if (rc == CURLE_OK) curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &http);

            if (sink.fp) {
                std::fflush(sink.fp);
                std::fclose(sink.fp);
                sink.fp = nullptr;
            }

            if (m_stop.load(std::memory_order_acquire)) {
                std::remove(partPath.c_str());
                break;
            }

            if (rc == CURLE_OK && http == 200) {
                const bool magicOk = (sink.headerLen == 4 && std::memcmp(sink.header, "OggS", 4) == 0);
                const bool sizeOk  = (sink.bytes >= 256) && (task.expectedSize == 0 || sink.bytes == task.expectedSize);
                const std::string gotSha = sink.sha.finalHex();
                const bool shaOk   = task.expectedSha.empty() || (gotSha == task.expectedSha);

                if (magicOk && sizeOk && shaOk) {
                    std::remove(finalPath.c_str());
                    if (std::rename(partPath.c_str(), finalPath.c_str()) == 0) {
                        ok = true;
                        manifest[task.tidHex] = ManifestEntry{sink.bytes, gotSha};
                        manifestDirty = true;

                        // Clear negative-miss and stale LRU entry so new sound is immediately playable
                        std::lock_guard<std::mutex> clk(m_cacheMu);
                        m_knownMissing.erase(task.tid);
                        for (auto it = m_lru.begin(); it != m_lru.end(); ++it) {
                            if (it->tid == task.tid) {
                                m_lru.erase(it);
                                break;
                            }
                        }
                    } else {
                        std::remove(partPath.c_str());
                        errLabel = "Error de escritura";
                    }
                } else {
                    std::remove(partPath.c_str());
                    errLabel = "Archivo incompleto";
                }
            } else {
                std::remove(partPath.c_str());
                errLabel = (rc == CURLE_OPERATION_TIMEDOUT) ? "Tiempo agotado" : "Error de conexion";
            }
        } else {
            errLabel = "Error de SD";
        }

        {
            std::lock_guard<std::mutex> lk(m_hudMu);
            if (ok) {
                m_hud.items[i].status = ItemStatus::Done;
                m_hud.items[i].progress = 1.f;
                m_hud.items[i].statusText = "Listo";
                m_hud.completedCount++;
            } else {
                m_hud.items[i].status = ItemStatus::Error;
                m_hud.items[i].statusText = errLabel;
                m_hud.errorCount++;
            }
            m_hudDirty = true;
        }
    }

    if (manifestDirty) {
        saveManifestAtomic(manifest);
    }

    {
        std::lock_guard<std::mutex> lk(m_hudMu);
        m_hud.active = false;
        m_hud.finished = true;
        m_hudHoldTimer = 2.4f;
        m_hudDirty = true;
    }

    curl_easy_cleanup(curl);
    cards::threadDone();
#else
    (void)targets;
#endif
}

bool JingleManager::update(float dt, cards::Audio& audio) {
    bool needsRedraw = false;

    // 1. Poll decoded jingle ready from worker thread (only plays if enabled and generation matches)
    if (audio.isOpen()) {
        std::shared_ptr<std::vector<std::uint8_t>> toPlay;
        {
            std::lock_guard<std::mutex> lk(m_readyMu);
            if (m_readyPcm && m_enabled.load(std::memory_order_acquire) &&
                m_readyGen == m_playGen.load(std::memory_order_acquire)) {
                toPlay = std::move(m_readyPcm);
            } else if (m_readyPcm) {
                m_readyPcm.reset();
            }
        }
        if (toPlay && m_enabled.load(std::memory_order_acquire)) {
            audio.playJinglePcm(std::move(toPlay));
        }
    }

    // 2. Poll completion of background download sync job
    if (m_syncRunning && m_syncJob.valid() &&
        m_syncJob.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        m_syncJob.get();
        m_syncRunning = false;
        m_completedInitialSync = true;
        if (m_hasQueuedResync && !m_stop.load(std::memory_order_acquire)) {
            m_hasQueuedResync = false;
            auto nextTargets = std::move(m_queuedResyncTargets);
            m_queuedResyncTargets.clear();
            for (const auto& t : nextTargets) m_syncedTids.insert(t.tid);
            m_syncRunning = true;
            m_syncJob = std::async(std::launch::async, [this, nextTargets = std::move(nextTargets)]() mutable {
                runSyncJob(std::move(nextTargets));
            });
        }
    }

    // 3. Advance smooth HUD fade & auto-hide timer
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
                needsRedraw = true; // Keep equalizer animation running smoothly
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

bool JingleManager::isHudVisible() const {
    std::lock_guard<std::mutex> lk(m_hudMu);
    return m_hud.visible && (m_hud.active || m_hud.alpha > 0.004f);
}

float JingleManager::hudBottomY() const {
    std::lock_guard<std::mutex> lk(m_hudMu);
    if (!m_hud.visible || m_hud.alpha <= 0.005f || m_hud.items.empty()) return 0.f;
    const int visRows = std::min(static_cast<int>(m_hud.items.size()), 3);
    const float cardH = 34.f + static_cast<float>(visRows) * 31.f + 9.f;
    return 110.f + cardH + 10.f;
}

void JingleManager::drawDownloadHud(nxui::Renderer& r, nxui::Font* titleFont, nxui::Font* subFont,
                                    float nowSec, float globalAlpha) const {
    DownloadHudState snap;
    {
        std::lock_guard<std::mutex> lk(m_hudMu);
        if (!m_hud.visible || m_hud.alpha <= 0.005f || m_hud.items.empty()) return;
        snap = m_hud;
    }

    const float a = std::clamp(snap.alpha * globalAlpha, 0.f, 1.f);
    if (a <= 0.005f) return;

    // Select up to 3 visible rows centered around the active downloading file so every file
    // gets its own individual progress bar, game name, and live status without crowding the screen.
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
    const float cardY = 110.f + slideOff;
    constexpr float kCardW = 286.f;
    constexpr float kHeaderH = 34.f;
    constexpr float kRowH = 31.f;
    constexpr float kPadB = 9.f;
    const float cardH = kHeaderH + static_cast<float>(visRows) * kRowH + kPadB;

    const nxui::Rect card{kCardX, cardY, kCardW, cardH};
    const nxui::Color bgCol(0.052f, 0.078f, 0.118f, 0.94f * a);
    const nxui::Color borderCol = snap.active
        ? nxui::Color(0.24f, 0.78f, 1.0f, 0.78f * a)
        : (snap.errorCount > 0 && snap.completedCount == 0
            ? nxui::Color(0.95f, 0.42f, 0.36f, 0.78f * a)
            : nxui::Color(0.28f, 0.90f, 0.56f, 0.78f * a));

    r.drawRoundedRect({card.x - 3.f, card.y - 3.f, card.width + 6.f, card.height + 6.f},
                      nxui::Color(0.08f, 0.68f, 1.0f, (snap.active ? 0.14f : 0.08f) * a), 15.f);
    r.drawRoundedRect(card, bgCol, 12.f);
    r.drawRoundedRectOutline(card, borderCol, 12.f, 1.3f);

    // Animated equalizer bars (sound-wave animation in top-left corner while downloading)
    const float icoX = kCardX + 12.f;
    const float icoBotY = cardY + 23.f;
    for (int b = 0; b < 4; ++b) {
        const float phase = nowSec * 7.2f + static_cast<float>(b) * 1.15f;
        const float h = snap.active
            ? (4.5f + 9.5f * (0.5f + 0.5f * std::sin(phase)))
            : (5.0f + static_cast<float>((b == 1 || b == 2) ? 4 : 1));
        const nxui::Color barCol = snap.active
            ? nxui::Color(0.22f, 0.84f, 1.0f, 0.96f * a)
            : nxui::Color(0.32f, 0.94f, 0.62f, 0.96f * a);
        r.drawRoundedRect({icoX + static_cast<float>(b) * 4.5f, icoBotY - h, 2.8f, h}, barCol, 1.4f);
    }

    // Header title + count badge
    nxui::Font* hdrFont = titleFont ? titleFont : subFont;
    if (hdrFont) {
        const std::string hdrTitle = snap.active
            ? "Descargando sonidos"
            : (snap.completedCount > 0 ? "Sonidos listos" : "Sin descarga");
        const float hdrScale = titleFont ? 0.64f : 0.74f;
        r.drawText(hdrTitle, {kCardX + 36.f, cardY + 8.f}, hdrFont,
                   nxui::Color(0.94f, 0.97f, 1.0f, 0.98f * a), hdrScale);
    }
    if (subFont) {
        char cntBuf[24]{};
        const int doneSum = snap.completedCount + snap.errorCount;
        std::snprintf(cntBuf, sizeof(cntBuf), "%d/%d", std::min(doneSum, snap.totalCount), snap.totalCount);
        const float cScale = 0.66f;
        const nxui::Vec2 csz = subFont->measure(cntBuf);
        r.drawText(cntBuf, {kCardX + kCardW - 12.f - csz.x * cScale, cardY + 10.f}, subFont,
                   nxui::Color(0.56f, 0.86f, 1.0f, 0.94f * a), cScale);
    }

    r.drawLine({kCardX + 10.f, cardY + kHeaderH - 2.f},
               {kCardX + kCardW - 10.f, cardY + kHeaderH - 2.f},
               nxui::Color(0.20f, 0.30f, 0.42f, 0.50f * a), 1.f);

    // Individual per-file rows: Game Name + Status + Individual Progress Bar
    constexpr float kRowPadX = 12.f;
    const float barW = kCardW - kRowPadX * 2.f;
    constexpr float kBarH = 5.5f;

    for (int rIdx = 0; rIdx < visRows; ++rIdx) {
        const auto& item = snap.items[static_cast<std::size_t>(startRow + rIdx)];
        const float ry = cardY + kHeaderH + static_cast<float>(rIdx) * kRowH;

        const float nameScale = 0.64f;
        const float statScale = 0.60f;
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
            else if (item.status == ItemStatus::Error)  stCol = nxui::Color(0.98f, 0.46f, 0.42f, 0.96f * a);
            r.drawText(item.statusText, {kCardX + kCardW - kRowPadX - stW, ry + 4.f}, subFont, stCol, statScale);
        }

        // Individual file progress bar track + fill
        const float by = ry + 20.f;
        const float br = kBarH * 0.5f;
        r.drawRoundedRect({kCardX + kRowPadX, by, barW, kBarH},
                          nxui::Color(0.12f, 0.17f, 0.24f, 0.95f * a), br);

        float prog = std::clamp(item.progress, 0.f, 1.f);
        if (item.status == ItemStatus::Downloading && prog < 0.04f) {
            // Subtle indeterminate pulse while connecting/waiting for first byte
            const float pulseW = barW * 0.24f;
            const float travel = barW - pulseW;
            const float px = kCardX + kRowPadX + travel * (0.5f + 0.5f * std::sin(nowSec * 4.5f));
            r.drawRoundedRect({px, by, pulseW, kBarH},
                              nxui::Color(0.20f, 0.78f, 1.0f, 0.82f * a), br);
        } else if (prog > 0.005f || item.status == ItemStatus::Error) {
            const float fw = (item.status == ItemStatus::Error)
                ? std::max(kBarH, barW * std::max(prog, 0.18f))
                : std::clamp(barW * prog, kBarH, barW);
            nxui::Color fillCol(0.18f, 0.78f, 1.0f, 0.98f * a);
            if (item.status == ItemStatus::Done)       fillCol = nxui::Color(0.28f, 0.92f, 0.56f, 0.98f * a);
            else if (item.status == ItemStatus::Error) fillCol = nxui::Color(0.94f, 0.36f, 0.34f, 0.94f * a);
            r.drawRoundedRect({kCardX + kRowPadX, by, fw, kBarH}, fillCol, br);
        }
    }
}

} // namespace xciflow
