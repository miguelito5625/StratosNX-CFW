#include "Audio.hpp"

#include <SDL2/SDL.h>
#include <SDL2/SDL_mixer.h>
#include <nxui/core/ThreadPool.hpp>
#include <switch.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <complex>
#include <mutex>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>

namespace cards {
namespace {

constexpr const char* kSounds = "sdmc:/switch/SwitchU/sounds/wiiu";
std::atomic<bool> g_trackEnded{false};

void onTrackEnded() { g_trackEnded = true; } // SDL_mixer's thread: just a flag

// The bars: every mix SDL makes (4096 samples) is cut into four 1024-sample
// slices, each one's levels per band kept; the screen shows the slice that's
// being heard now, so they move 43 times a second. SDL's audio thread.
constexpr int kFft = 1024, kRate = 44100, kSlices = 4;
std::mutex g_vizMu;
std::array<std::array<float, Audio::kBands>, kSlices> g_viz{};
int g_vizCount = 0;
unsigned long long g_vizTick = 0;

void fft(std::vector<std::complex<float>>& a) { // in place, radix 2
    const size_t n = a.size();
    for (size_t i = 1, j = 0; i < n; ++i) {
        size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(a[i], a[j]);
    }
    for (size_t len = 2; len <= n; len <<= 1) {
        const float ang = -2.f * 3.14159265f / static_cast<float>(len);
        const std::complex<float> step(std::cos(ang), std::sin(ang));
        for (size_t i = 0; i < n; i += len) {
            std::complex<float> w(1.f, 0.f);
            for (size_t k = 0; k < len / 2; ++k) {
                const std::complex<float> u = a[i + k], v = a[i + k + len / 2] * w;
                a[i + k] = u + v;
                a[i + k + len / 2] = u - v;
                w *= step;
            }
        }
    }
}

void onMixed(void*, Uint8* stream, int len) {
    static std::vector<std::complex<float>> buf(kFft);
    static std::vector<float> window;
    static std::array<int, Audio::kBands + 1> edges{};
    if (window.empty()) { // once: a Hann window, and each band's first bin (log spaced)
        window.resize(kFft);
        for (int i = 0; i < kFft; ++i) window[i] = 0.5f - 0.5f * std::cos(2.f * 3.14159265f * i / (kFft - 1));
        for (int b = 0; b <= Audio::kBands; ++b) {
            const float hz = 50.f * std::pow(16000.f / 50.f, static_cast<float>(b) / Audio::kBands);
            edges[b] = std::max(b == 0 ? 1 : edges[b - 1] + 1, static_cast<int>(hz * kFft / kRate));
        }
    }
    const auto* s = reinterpret_cast<const Sint16*>(stream);
    const int frames = len / 4; // 16-bit stereo
    std::array<std::array<float, Audio::kBands>, kSlices> out{};
    int n = 0;
    for (int start = 0; start + kFft <= frames && n < kSlices; start += kFft, ++n) {
        for (int i = 0; i < kFft; ++i)
            buf[i] = {(s[(start + i) * 2] + s[(start + i) * 2 + 1]) * (0.5f / 32768.f) * window[i], 0.f};
        fft(buf);
        for (int b = 0; b < Audio::kBands; ++b) {
            float peak = 0.f;
            for (int i = edges[b]; i < std::min(edges[b + 1], kFft / 2); ++i) peak = std::max(peak, std::abs(buf[i]));
            const float db = 20.f * std::log10(peak / (kFft / 4.f) + 1e-6f); // a full-scale tone is 0 dB
            out[n][b] = std::clamp((db + 62.f) / 56.f, 0.f, 1.f);         // -62..-6 dB
        }
    }
    std::lock_guard<std::mutex> lk(g_vizMu);
    g_viz = out;
    g_vizCount = n;
    g_vizTick = armGetSystemTick();
}

void putUtf8(std::string& out, unsigned cp) {
    if (cp < 0x80) {
        out += static_cast<char>(cp);
    } else if (cp < 0x800) {
        out += static_cast<char>(0xC0 | (cp >> 6));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else {
        out += static_cast<char>(0xE0 | (cp >> 12));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    }
}

// A song's title from its ID3v2 tag (the TIT2 frame), "" if it has none.
std::string id3Title(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    unsigned char head[10];
    if (!in.read(reinterpret_cast<char*>(head), 10) || head[0] != 'I' || head[1] != 'D' || head[2] != '3') return {};
    const int version = head[3];
    auto syncsafe = [](const unsigned char* p) { return (p[0] << 21) | (p[1] << 14) | (p[2] << 7) | p[3]; };
    const size_t size = std::min<size_t>(static_cast<size_t>(syncsafe(head + 6)), 256 * 1024);
    std::string tag(size, '\0');
    in.read(&tag[0], static_cast<std::streamsize>(size));
    tag.resize(static_cast<size_t>(in.gcount()));
    const auto* t = reinterpret_cast<const unsigned char*>(tag.data());
    for (size_t i = 0; i + 10 <= tag.size();) {
        if (t[i] == 0) break; // padding
        const size_t frame = version >= 4 ? static_cast<size_t>(syncsafe(t + i + 4))
                                          : (static_cast<size_t>(t[i + 4]) << 24) | (t[i + 5] << 16) | (t[i + 6] << 8) | t[i + 7];
        if (frame == 0 || i + 10 + frame > tag.size()) break;
        if (tag.compare(i, 4, "TIT2") == 0) {
            const unsigned char* p = t + i + 11;
            const size_t n = frame - 1;
            std::string out;
            switch (t[i + 10]) { // the text's encoding
                case 0: // Latin-1
                    for (size_t k = 0; k < n; ++k) putUtf8(out, p[k]);
                    break;
                case 1: // UTF-16 with a byte order mark
                case 2: { // UTF-16 big endian
                    bool little = false;
                    size_t k = 0;
                    if (t[i + 10] == 1 && n >= 2) {
                        little = p[0] == 0xFF && p[1] == 0xFE;
                        k = 2;
                    }
                    for (; k + 1 < n; k += 2) putUtf8(out, little ? p[k] | (p[k + 1] << 8) : (p[k] << 8) | p[k + 1]);
                    break;
                }
                default: // UTF-8
                    out.assign(reinterpret_cast<const char*>(p), n);
                    break;
            }
            while (!out.empty() && (out.back() == '\0' || out.back() == ' ')) out.pop_back();
            return out;
        }
        i += 10 + frame;
    }
    return {};
}

// An MP3's length: its Xing/Info frame count if it has one, else its size at
// the first frame's bit rate. 0 when it can't tell (not an MP3).
float mp3Seconds(const std::string& path) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in) return 0.f;
    const long long fileSize = static_cast<long long>(in.tellg());
    in.seekg(0);
    std::vector<unsigned char> b(64 * 1024);
    in.read(reinterpret_cast<char*>(b.data()), static_cast<std::streamsize>(b.size()));
    b.resize(static_cast<size_t>(in.gcount()));
    size_t at = 0;
    if (b.size() > 10 && b[0] == 'I' && b[1] == 'D' && b[2] == '3')
        at = 10 + ((b[6] << 21) | (b[7] << 14) | (b[8] << 7) | b[9]);
    long long audioStart = static_cast<long long>(at);
    if (at >= b.size()) { // a big tag: read on from after it
        in.clear();
        in.seekg(static_cast<std::streamoff>(at));
        b.assign(4096, 0);
        in.read(reinterpret_cast<char*>(b.data()), 4096);
        b.resize(static_cast<size_t>(in.gcount()));
        at = 0;
    }
    for (; at + 4 < b.size(); ++at)
        if (b[at] == 0xFF && (b[at + 1] & 0xE0) == 0xE0) break;
    if (at + 4 >= b.size()) return 0.f;
    const int version = (b[at + 1] >> 3) & 3; // 3 MPEG-1, 2 MPEG-2, 0 MPEG-2.5
    const int layer = (b[at + 1] >> 1) & 3;   // 1 = Layer III
    const int rateIndex = (b[at + 2] >> 4) & 15, freqIndex = (b[at + 2] >> 2) & 3;
    const bool mono = ((b[at + 3] >> 6) & 3) == 3;
    if (layer != 1 || version == 1 || rateIndex == 0 || rateIndex == 15 || freqIndex == 3) return 0.f;
    static const int kRates1[] = {0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320};
    static const int kRates2[] = {0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160};
    static const int kFreqs[] = {44100, 48000, 32000};
    const bool mpeg1 = version == 3;
    const int kbps = (mpeg1 ? kRates1 : kRates2)[rateIndex];
    const int freq = kFreqs[freqIndex] >> (mpeg1 ? 0 : version == 2 ? 1 : 2);
    const int samples = mpeg1 ? 1152 : 576;
    // A Xing/Info frame (variable bit rate): the number of frames.
    const size_t side = mpeg1 ? (mono ? 17 : 32) : (mono ? 9 : 17);
    const size_t x = at + 4 + side;
    if (x + 12 <= b.size() && (std::equal(b.begin() + x, b.begin() + x + 4, "Xing") || std::equal(b.begin() + x, b.begin() + x + 4, "Info"))
        && (b[x + 7] & 1)) {
        const unsigned frames = (static_cast<unsigned>(b[x + 8]) << 24) | (b[x + 9] << 16) | (b[x + 10] << 8) | b[x + 11];
        return static_cast<float>(frames) * samples / freq;
    }
    return static_cast<float>(fileSize - audioStart) * 8.f / (kbps * 1000.f);
}

// A whole file (empty if it isn't there).
std::vector<unsigned char> readAll(const std::string& path) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in) return {};
    std::vector<unsigned char> data(static_cast<size_t>(in.tellg()));
    in.seekg(0);
    in.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(data.size()));
    data.resize(static_cast<size_t>(in.gcount()));
    return data;
}

// Off the screen's core, below its priority (std::async threads start on its).
void offTheScreensCore() {
    nxui::moveToWorkerCores();
    svcSetThreadPriority(CUR_THREAD_HANDLE, 0x3B);
}

// Without a tag: "bg_3" -> "Bg 3".
std::string fromFileName(const std::string& path) {
    std::string s = std::filesystem::path(path).stem().string();
    for (char& c : s)
        if (c == '_' || c == '-') c = ' ';
    if (!s.empty()) s[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(s[0])));
    return s;
}

// Synthesizes a crisp, preloaded tactile cartridge insertion SFX in memory
// (mechanical spring-latch click + subtle rising digital confirmation chime, 44.1 kHz 16-bit stereo WAV).
std::vector<unsigned char> buildCartInsertWav() {
    constexpr std::uint32_t kSr = 44100;
    constexpr std::uint16_t kCh = 2;
    constexpr std::uint16_t kBits = 16;
    constexpr float kDurSec = 0.27f;
    constexpr std::uint32_t kFrames = static_cast<std::uint32_t>(kSr * kDurSec);
    constexpr std::uint32_t kDataBytes = kFrames * kCh * (kBits / 8);
    constexpr float kTwoPi = 6.28318530717958647692f;

    std::vector<unsigned char> wav(44 + kDataBytes, 0);
    auto putU16 = [&](std::size_t off, std::uint16_t v) {
        wav[off + 0] = static_cast<unsigned char>(v & 0xFFu);
        wav[off + 1] = static_cast<unsigned char>((v >> 8) & 0xFFu);
    };
    auto putU32 = [&](std::size_t off, std::uint32_t v) {
        wav[off + 0] = static_cast<unsigned char>(v & 0xFFu);
        wav[off + 1] = static_cast<unsigned char>((v >> 8) & 0xFFu);
        wav[off + 2] = static_cast<unsigned char>((v >> 16) & 0xFFu);
        wav[off + 3] = static_cast<unsigned char>((v >> 24) & 0xFFu);
    };

    std::memcpy(wav.data() + 0, "RIFF", 4);
    putU32(4, 36 + kDataBytes);
    std::memcpy(wav.data() + 8, "WAVE", 4);
    std::memcpy(wav.data() + 12, "fmt ", 4);
    putU32(16, 16);
    putU16(20, 1); // PCM
    putU16(22, kCh);
    putU32(24, kSr);
    putU32(28, kSr * kCh * (kBits / 8));
    putU16(32, kCh * (kBits / 8));
    putU16(34, kBits);
    std::memcpy(wav.data() + 36, "data", 4);
    putU32(40, kDataBytes);

    std::uint32_t rng = 0x9E3779B9u;
    auto nextNoise = [&]() -> float {
        rng = rng * 1664525u + 1013904223u;
        return static_cast<float>(static_cast<std::int32_t>(rng >> 8)) * (1.f / 8388608.f);
    };

    float bodyPhase = 0.f;
    float prevNoise = 0.f;
    auto* pcm = reinterpret_cast<std::int16_t*>(wav.data() + 44);

    for (std::uint32_t i = 0; i < kFrames; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(kSr);

        // 1. Tactile mechanical seat thump (0..22 ms, fast downward pitch drop 220 -> 92 Hz)
        const float bodyFreq = 92.f + 128.f * std::exp(-t * 190.f);
        bodyPhase += kTwoPi * bodyFreq / static_cast<float>(kSr);
        const float bodyEnv = std::exp(-t * 145.f) * std::min(1.f, t / 0.0012f);
        const float mechThump = std::sin(bodyPhase) * bodyEnv * 0.44f;

        // 2. Crisp plastic/spring latch transient click (0..10 ms)
        const float rawN = nextNoise();
        const float hpNoise = rawN - 0.65f * prevNoise;
        prevNoise = rawN;
        const float click1Env = std::exp(-t * 420.f);
        const float click1 = (std::sin(kTwoPi * 1780.f * t) * 0.65f + hpNoise * 0.35f) * click1Env * 0.30f;

        // 3. Secondary spring-lock micro-tick at t = 19 ms
        float click2 = 0.f;
        if (t >= 0.019f) {
            const float dt2 = t - 0.019f;
            const float env2 = std::exp(-dt2 * 360.f) * std::min(1.f, dt2 / 0.0008f);
            click2 = std::sin(kTwoPi * 2420.f * dt2) * env2 * 0.19f;
        }

        // 4. Subtle two-note crystalline digital confirmation chime (E5 -> B5)
        float chimeL = 0.f;
        float chimeR = 0.f;
        if (t >= 0.022f) {
            const float dtA = t - 0.022f;
            const float envA = std::min(1.f, dtA / 0.0045f) * std::exp(-dtA * 18.5f);
            const float toneA = std::sin(kTwoPi * 659.25f * dtA) * 0.78f
                              + std::sin(kTwoPi * 1318.5f * dtA) * 0.22f;
            chimeL += toneA * envA * 0.18f;
            chimeR += toneA * envA * 0.16f;
        }
        if (t >= 0.064f) {
            const float dtB = t - 0.064f;
            const float envB = std::min(1.f, dtB / 0.0055f) * std::exp(-dtB * 14.5f);
            const float toneB = std::sin(kTwoPi * 987.77f * dtB) * 0.80f
                              + std::sin(kTwoPi * 1975.53f * dtB) * 0.20f;
            chimeL += toneB * envB * 0.17f;
            chimeR += toneB * envB * 0.20f;
        }

        // Smooth fade-out tail on last 15 ms to guarantee zero pop
        const float tail = std::clamp((kDurSec - t) / 0.015f, 0.f, 1.f);
        const float sL = std::tanh((mechThump + click1 + click2 + chimeL) * 1.15f) * tail;
        const float sR = std::tanh((mechThump + click1 + click2 + chimeR) * 1.15f) * tail;

        pcm[i * 2 + 0] = static_cast<std::int16_t>(std::clamp(sL * 31000.f, -32767.f, 32767.f));
        pcm[i * 2 + 1] = static_cast<std::int16_t>(std::clamp(sR * 31000.f, -32767.f, 32767.f));
    }
    return wav;
}

} // namespace

// The songs, their titles and lengths, and the sounds: read on a thread (the
// SD card can be busy for seconds; HOME's start waited 250 ms on these).
bool Audio::start() {
    std::srand(static_cast<unsigned>(armGetSystemTick())); // HOME starts afresh after every game: else the same "random" songs
    // SDL's audio device, on a thread (update carries on when it's open): at HOME's
    // start-up it was part of the freeze before the first frame on the way back from
    // a game, and on the screen's thread a stall of up to 80 ms (perf.log).
    m_openJob = std::async(std::launch::async, []() {
        offTheScreensCore();
        return SDL_InitSubSystem(SDL_INIT_AUDIO) >= 0 && Mix_OpenAudio(44100, MIX_DEFAULT_FORMAT, 2, 4096) >= 0;
    });
    return true;
}

void Audio::opened() {
    Mix_AllocateChannels(8);
    Mix_ReserveChannels(1); // Channel 0 dedicated exclusively to cartridge jingles (never overlaps UI SFX)
    m_open = true;
    Mix_Volume(-1, MIX_MAX_VOLUME * m_soundVolume / 100);
    Mix_HookMusicFinished(onTrackEnded);
    Mix_SetPostMix(onMixed, nullptr);

    // Preload synthesized tactile cartridge insertion SFX directly in RAM (zero SD I/O)
    // as an immediate fallback (overridden automatically if custom SFX pack provides cart_insert.wav).
    {
        const std::vector<unsigned char> insertWav = buildCartInsertWav();
        if (SDL_RWops* rw = SDL_RWFromConstMem(insertWav.data(), static_cast<int>(insertWav.size()))) {
            if (Mix_Chunk* c = Mix_LoadWAV_RW(rw, 1)) {
                m_chunks.push_back({"cart_insert", c});
            }
        }
    }
    const std::vector<std::string> customDirs = m_sfxSearchDirs;
    m_infoJob = std::async(std::launch::async, [customDirs]() {
        offTheScreensCore();
        Loaded l;
        std::error_code ec;
        if (!customDirs.empty()) {
            // Theme-specific SFX pack: load every *.wav across search directories (SD first, romfs fallback).
            std::vector<std::string> seenStems;
            for (const std::string& dir : customDirs) {
                ec.clear();
                if (!std::filesystem::exists(dir, ec)) continue;
                for (const auto& e : std::filesystem::directory_iterator(dir, ec)) {
                    if (!e.is_regular_file()) continue;
                    std::string ext = e.path().extension().string();
                    for (char& ch : ext) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                    if (ext != ".wav") continue;
                    const std::string stem = e.path().stem().string();
                    if (stem.empty()) continue;
                    if (std::find(seenStems.begin(), seenStems.end(), stem) != seenStems.end()) continue;
                    auto bytes = readAll(e.path().string());
                    if (!bytes.empty()) {
                        seenStems.push_back(stem);
                        l.sounds.emplace_back(stem, std::move(bytes));
                    }
                }
            }
            return l;
        }
        for (const auto& e : std::filesystem::directory_iterator(std::string(kSounds) + "/music", ec)) {
            const std::string ext = e.path().extension().string();
            if (ext == ".mp3" || ext == ".ogg" || ext == ".MP3" || ext == ".OGG") l.tracks.push_back(e.path().string());
        }
        std::sort(l.tracks.begin(), l.tracks.end());
        for (const std::string& t : l.tracks) {
            const std::string title = id3Title(t);
            l.titles.push_back(title.empty() ? fromFileName(t) : title);
            l.lengths.push_back(mp3Seconds(t));
        }
        for (const char* name : {"navigation", "activation", "confirm", "launch_game", "show_modal", "hide_modal",
                                 "tab_transition", "toggle_on", "toggle_off"})
            l.sounds.emplace_back(name, readAll(std::string(kSounds) + "/sfx/" + name + ".wav"));
        return l;
    });
    setMusic(m_music, m_volume); // (as HOME asked meanwhile)
}

void Audio::stop() {
    if (m_openJob.valid() && m_openJob.get()) m_open = true; // (it opened just now: closed below)
    if (!m_open) return;
    if (m_infoJob.valid()) m_infoJob.wait();
    if (m_trackJob.valid()) m_trackJob.wait();
    Mix_HookMusicFinished(nullptr);
    Mix_SetPostMix(nullptr, nullptr);
    Mix_HaltMusic();
    Mix_HaltChannel(-1);
    if (m_jingleChunk) {
        Mix_FreeChunk(m_jingleChunk);
        m_jingleChunk = nullptr;
    }
    m_jinglePcm.reset();
    if (m_current) Mix_FreeMusic(m_current);
    m_current = nullptr;
    m_trackData.clear();
    for (auto& [name, c] : m_chunks) Mix_FreeChunk(c);
    m_chunks.clear();
    Mix_CloseAudio();
    m_open = false;
}

void Audio::setMusic(bool on, int volume) {
    m_music = on;
    m_volume = std::clamp(volume, 0, 100);
    if (!m_open) return;
    Mix_VolumeMusic(MIX_MAX_VOLUME * m_volume / 100);
    if (!on) {
        Mix_HaltMusic();
        m_isPlaying = false;
        m_playing = m_wantTrack = -1;
        g_trackEnded = false;
        return;
    }
    if (!m_isPlaying && m_wantTrack < 0) g_trackEnded = true; // start one now (update)
}

// The song is read into memory on a thread and played from there (update):
// streamed from the SD card, SDL's audio thread read it while holding the
// lock every sound and frame needed, so a busy card froze the screen.
void Audio::startTrack(size_t index) {
    if (m_tracks.empty()) return;
    index %= m_tracks.size();
    g_trackEnded = false;
    m_playing = static_cast<long>(index);
    m_track = index + 1;
    m_position = 0.f;
    m_wantTrack = static_cast<long>(index);
    loadWanted();
}

void Audio::loadWanted() {
    if (m_trackJob.valid() || m_wantTrack < 0) return; // one at a time: the newest next
    m_jobTrack = m_wantTrack;
    const std::string path = m_tracks[(size_t)m_jobTrack];
    m_trackJob = std::async(std::launch::async, [path]() {
        offTheScreensCore();
        return readAll(path);
    });
}

void Audio::update() {
    // Where the song is (for the progress bar): playing time since the last frame.
    const unsigned long long now = armGetSystemTick();
    if (m_lastTick && m_isPlaying && !m_userPaused && !m_sysPaused)
        m_position += static_cast<float>(armTicksToNs(now - m_lastTick)) / 1e9f;
    m_lastTick = now;
    if (m_openJob.valid()) { // the device is opening
        if (m_openJob.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
        if (m_openJob.get()) opened();
    }
    if (!m_open) return;
    if (m_infoJob.valid()) { // the songs and sounds are read
        if (m_infoJob.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
        Loaded l = m_infoJob.get();
        m_tracks = std::move(l.tracks);
        m_titles = std::move(l.titles);
        m_lengths = std::move(l.lengths);
        for (auto& [name, bytes] : l.sounds)
            if (!bytes.empty())
                if (SDL_RWops* rw = SDL_RWFromConstMem(bytes.data(), static_cast<int>(bytes.size())))
                    if (Mix_Chunk* c = Mix_LoadWAV_RW(rw, 1)) {
                        // Replace any fallback chunk with the same name (e.g. cart_insert) cleanly.
                        bool replaced = false;
                        for (auto& [existingName, existingChunk] : m_chunks) {
                            if (existingName == name) {
                                if (existingChunk) Mix_FreeChunk(existingChunk);
                                existingChunk = c;
                                replaced = true;
                                break;
                            }
                        }
                        if (!replaced) m_chunks.push_back({name, c});
                    }
    }
    if (m_trackJob.valid() && m_trackJob.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        std::vector<unsigned char> data = m_trackJob.get();
        if (m_jobTrack == m_wantTrack && m_music) { // the one wanted (not one skipped past meanwhile)
            m_wantTrack = -1;
            Mix_HookMusicFinished(nullptr); // halting the old one isn't "it ended"
            Mix_HaltMusic();
            Mix_HookMusicFinished(onTrackEnded);
            g_trackEnded = false;
            if (m_current) Mix_FreeMusic(m_current);
            m_current = nullptr;
            m_trackData = std::move(data); // after the old song let go of its bytes
            if (!m_trackData.empty())
                if (SDL_RWops* rw = SDL_RWFromConstMem(m_trackData.data(), static_cast<int>(m_trackData.size())))
                    m_current = Mix_LoadMUS_RW(rw, 1);
            m_isPlaying = m_current != nullptr;
            m_userPaused = false;
            m_position = 0.f;
            if (m_current) {
                Mix_VolumeMusic(MIX_MAX_VOLUME * m_volume / 100);
                Mix_FadeInMusic(m_current, 1, 600);
                if (m_sysPaused) Mix_PauseMusic();
            }
        }
        loadWanted(); // one asked for while this was read
    }
    if (!m_music || m_tracks.empty() || !g_trackEnded.exchange(false)) return;
    m_isPlaying = false;
    if (m_repeat && m_playing >= 0) startTrack(static_cast<size_t>(m_playing));
    else startTrack(m_shuffle && m_tracks.size() > 1 ? shuffled() : m_track);
}

size_t Audio::shuffled() const {
    size_t i = static_cast<size_t>(std::rand()) % (m_tracks.size() - 1);
    if (m_playing >= 0 && i >= static_cast<size_t>(m_playing)) ++i; // never the same song again
    return i;
}

void Audio::skip(int dir) {
    if (!m_open || m_tracks.empty()) return;
    m_music = true;
    const long n = static_cast<long>(m_tracks.size());
    if (m_shuffle && dir > 0 && n > 1) {
        startTrack(shuffled());
        return;
    }
    const long from = m_playing < 0 ? 0 : m_playing;
    startTrack(static_cast<size_t>(((from + dir) % n + n) % n));
}

std::string Audio::trackName() const {
    if (m_playing < 0 || m_playing >= static_cast<long>(m_titles.size())) return {};
    return m_titles[(size_t)m_playing];
}

void Audio::setSounds(bool on, int volume) {
    m_sounds = on;
    if (volume >= 0) m_soundVolume = std::clamp(volume, 0, 100);
    if (m_open) Mix_Volume(-1, MIX_MAX_VOLUME * m_soundVolume / 100);
}

void Audio::play(const char* sound) {
    if (!m_open || !m_sounds || !sound) return;
    for (auto& [name, c] : m_chunks)
        if (name == sound) {
            Mix_PlayChannel(-1, c, 0);
            return;
        }
}

void Audio::playJinglePcm(std::shared_ptr<std::vector<std::uint8_t>> pcmBuf) {
    if (!m_open) return;
    // Immediately halt channel 0 so no two jingles ever overlap or queue behind each other.
    Mix_HaltChannel(0);
    if (m_jingleChunk) {
        Mix_FreeChunk(m_jingleChunk);
        m_jingleChunk = nullptr;
    }
    m_jinglePcm.reset();
    if (!m_sounds || !pcmBuf || pcmBuf->empty()) return;

    m_jinglePcm = std::move(pcmBuf);
    m_jingleChunk = Mix_QuickLoad_RAW(m_jinglePcm->data(), static_cast<Uint32>(m_jinglePcm->size()));
    if (!m_jingleChunk) {
        m_jinglePcm.reset();
        return;
    }
    Mix_Volume(0, MIX_MAX_VOLUME * m_soundVolume / 100);
    Mix_PlayChannel(0, m_jingleChunk, 0);
}

void Audio::stopJingle() {
    if (!m_open) return;
    Mix_HaltChannel(0);
    if (m_jingleChunk) {
        Mix_FreeChunk(m_jingleChunk);
        m_jingleChunk = nullptr;
    }
    m_jinglePcm.reset();
}

void Audio::fadeOut(int ms) {
    m_music = false; // the fade's end isn't a song ending: no next song during a launch (setMusic brings it back)
    if (m_open && m_isPlaying) Mix_FadeOutMusic(ms);
}

bool Audio::paused() const {
    return !m_open || !m_isPlaying || m_userPaused;
}

void Audio::togglePause() {
    if (!m_open) return;
    if (!m_isPlaying) { // nothing playing: a song now
        m_music = true;
        if (m_wantTrack < 0) g_trackEnded = true;
        return;
    }
    m_userPaused = !m_userPaused;
    if (m_userPaused) Mix_PauseMusic();
    else if (!m_sysPaused) Mix_ResumeMusic();
}

void Audio::spectrum(float* out) const {
    std::lock_guard<std::mutex> lk(g_vizMu);
    if (!m_open || g_vizCount == 0) {
        std::fill(out, out + kBands, 0.f);
        return;
    }
    // The slice being heard now: one per 1024 samples since that mix.
    const float ms = static_cast<float>(armTicksToNs(armGetSystemTick() - g_vizTick)) / 1e6f;
    const int i = std::clamp(static_cast<int>(ms / (1000.f * kFft / kRate)), 0, g_vizCount - 1);
    std::copy(g_viz[(size_t)i].begin(), g_viz[(size_t)i].end(), out);
}

float Audio::duration() const {
    return m_playing >= 0 && m_playing < static_cast<long>(m_lengths.size()) ? m_lengths[(size_t)m_playing] : 0.f;
}

void Audio::playTrack(size_t index) {
    if (!m_open || index >= m_tracks.size()) return;
    m_music = true;
    startTrack(index);
}

void Audio::pause() {
    m_sysPaused = true;
    if (m_open) {
        Mix_PauseMusic();
        Mix_HaltChannel(0);
    }
}

void Audio::resume() {
    m_sysPaused = false;
    if (m_open && !m_userPaused) Mix_ResumeMusic();
}

} // namespace cards
