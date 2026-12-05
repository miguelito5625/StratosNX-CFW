#include "VitaAudio.hpp"

#include <SDL2/SDL.h>
#include <SDL2/SDL_mixer.h>
#include <nxui/core/ThreadPool.hpp>

#ifdef __SWITCH__
#include <switch.h>
#endif

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>

namespace psvita {
namespace {

constexpr const char* kVitaMusicDir = "sdmc:/switch/SwitchU/sounds/psvita/music";
constexpr float kTwoPi = 6.28318530717958647692f;
std::atomic<bool> g_vitaTrackEnded{false};

void onVitaMusicFinished() {
    g_vitaTrackEnded.store(true, std::memory_order_release);
}

void pinAudioWorker() {
    nxui::moveToWorkerCores();
#ifdef __SWITCH__
    svcSetThreadPriority(CUR_THREAD_HANDLE, 0x3B);
#endif
}

std::vector<unsigned char> readBinaryFile(const std::string& path) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in) return {};
    const auto sz = in.tellg();
    if (sz <= 0 || sz > (32 * 1024 * 1024)) return {};
    std::vector<unsigned char> data(static_cast<std::size_t>(sz));
    in.seekg(0);
    in.read(reinterpret_cast<char*>(data.data()), sz);
    data.resize(static_cast<std::size_t>(in.gcount()));
    return data;
}

std::vector<unsigned char> makeWavBuffer(std::uint32_t sampleRate, std::uint32_t frames) {
    constexpr std::uint16_t kCh = 2;
    constexpr std::uint16_t kBits = 16;
    const std::uint32_t dataBytes = frames * kCh * (kBits / 8);
    std::vector<unsigned char> wav(44 + dataBytes, 0);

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
    putU32(4, 36 + dataBytes);
    std::memcpy(wav.data() + 8, "WAVE", 4);
    std::memcpy(wav.data() + 12, "fmt ", 4);
    putU32(16, 16);
    putU16(20, 1);
    putU16(22, kCh);
    putU32(24, sampleRate);
    putU32(28, sampleRate * kCh * (kBits / 8));
    putU16(32, kCh * (kBits / 8));
    putU16(34, kBits);
    std::memcpy(wav.data() + 36, "data", 4);
    putU32(40, dataBytes);
    return wav;
}

inline std::int16_t toPcm16(float x) {
    const float clamped = std::clamp(std::tanh(x), -0.995f, 0.995f);
    return static_cast<std::int16_t>(clamped * 31000.f);
}

// 1. Bubble cursor movement: warm, velvety, ultra-pleasant PS Vita water-droplet / marimba bubble tap (~68 ms)
std::vector<unsigned char> buildMoveSfx() {
    constexpr std::uint32_t kSr = 44100;
    constexpr float kDur = 0.068f;
    const std::uint32_t frames = static_cast<std::uint32_t>(kSr * kDur);
    auto wav = makeWavBuffer(kSr, frames);
    auto* pcm = reinterpret_cast<std::int16_t*>(wav.data() + 44);
    float ph1 = 0.f, ph2 = 0.f;

    for (std::uint32_t i = 0; i < frames; ++i) {
        const float t = static_cast<float>(i) / kSr;
        // Smooth, warm mid-range upward liquid droplet glide (470 -> 610 Hz, never shrill!)
        const float glide = 1.f - std::exp(-t * 58.f);
        const float f1 = 470.f + 140.f * glide;
        const float f2 = f1 * 1.498f; // soft musical perfect fifth harmonic
        ph1 += kTwoPi * f1 / kSr;
        ph2 += kTwoPi * f2 / kSr;

        // Silky cosine soft attack (4.5 ms) + velvety decay
        const float att = (t < 0.0045f) ? (0.5f - 0.5f * std::cos(3.14159265f * t / 0.0045f)) : 1.f;
        const float dec = std::exp(-t * 54.f);
        const float tail = std::clamp((kDur - t) / 0.012f, 0.f, 1.f);
        const float env = att * dec * tail;

        const float body = std::sin(ph1) * 0.84f + std::sin(ph2) * 0.16f;
        const float sL = body * env * 0.36f;
        const float sR = body * env * 0.34f;
        pcm[i * 2 + 0] = toPcm16(sL);
        pcm[i * 2 + 1] = toPcm16(sR);
    }
    return wav;
}

// 2. Bubble select / pop: luminous rising liquid bubble chime (~140 ms)
std::vector<unsigned char> buildSelectSfx() {
    constexpr std::uint32_t kSr = 44100;
    constexpr float kDur = 0.145f;
    const std::uint32_t frames = static_cast<std::uint32_t>(kSr * kDur);
    auto wav = makeWavBuffer(kSr, frames);
    auto* pcm = reinterpret_cast<std::int16_t*>(wav.data() + 44);
    float ph1 = 0.f;

    for (std::uint32_t i = 0; i < frames; ++i) {
        const float t = static_cast<float>(i) / kSr;
        // Quick liquid upward pitch bend (bubble pop)
        const float popFreq = 720.f + 560.f * (1.f - std::exp(-t * 68.f));
        ph1 += kTwoPi * popFreq / kSr;
        const float env1 = std::min(1.f, t / 0.003f) * std::exp(-t * 30.f);
        float sL = std::sin(ph1) * env1 * 0.40f;
        float sR = sL;

        // Subtle crystalline upper sparkle
        if (t >= 0.022f) {
            const float dt = t - 0.022f;
            const float env2 = std::min(1.f, dt / 0.004f) * std::exp(-dt * 24.f);
            const float bell = std::sin(kTwoPi * 1567.98f * dt) * 0.70f
                             + std::sin(kTwoPi * 2349.32f * dt) * 0.22f;
            sL += bell * env2 * 0.24f;
            sR += bell * env2 * 0.27f;
        }
        const float tail = std::clamp((kDur - t) / 0.015f, 0.f, 1.f);
        pcm[i * 2 + 0] = toPcm16(sL * tail);
        pcm[i * 2 + 1] = toPcm16(sR * tail);
    }
    return wav;
}

// 3. Vertical LiveArea page flip: airy glassy whoosh + chime shimmer (~190 ms)
std::vector<unsigned char> buildPageSfx() {
    constexpr std::uint32_t kSr = 44100;
    constexpr float kDur = 0.19f;
    const std::uint32_t frames = static_cast<std::uint32_t>(kSr * kDur);
    auto wav = makeWavBuffer(kSr, frames);
    auto* pcm = reinterpret_cast<std::int16_t*>(wav.data() + 44);
    std::uint32_t rng = 0x51A7F3C1u;
    float lp = 0.f;
    float ph = 0.f;

    for (std::uint32_t i = 0; i < frames; ++i) {
        const float t = static_cast<float>(i) / kSr;
        const float u = t / kDur;
        rng = rng * 1664525u + 1013904223u;
        const float noise = static_cast<float>(static_cast<std::int32_t>(rng >> 8)) * (1.f / 8388608.f);
        lp += (noise - lp) * 0.14f;
        const float whooshEnv = std::sin(u * 3.14159265f) * std::exp(-t * 8.f);
        const float air = (noise - lp) * whooshEnv * 0.14f;

        const float f = 540.f + 420.f * u;
        ph += kTwoPi * f / kSr;
        const float toneEnv = std::min(1.f, t / 0.018f) * std::exp(-t * 16.f);
        const float tone = (std::sin(ph) * 0.65f + std::sin(ph * 2.f) * 0.25f) * toneEnv * 0.26f;

        const float tail = std::clamp((kDur - t) / 0.02f, 0.f, 1.f);
        pcm[i * 2 + 0] = toPcm16((air + tone * 1.04f) * tail);
        pcm[i * 2 + 1] = toPcm16((air + tone * 0.96f) * tail);
    }
    return wav;
}

// 4. LiveArea film peel open: airy satin film unroll sweep + rising dreamy glassy triad (~320 ms)
std::vector<unsigned char> buildPeelOpenSfx() {
    constexpr std::uint32_t kSr = 44100;
    constexpr float kDur = 0.32f;
    const std::uint32_t frames = static_cast<std::uint32_t>(kSr * kDur);
    auto wav = makeWavBuffer(kSr, frames);
    auto* pcm = reinterpret_cast<std::int16_t*>(wav.data() + 44);
    const float notes[3] = {587.33f, 880.00f, 1174.66f}; // D5 - A5 - D6 glassy sparkle
    const float starts[3] = {0.025f, 0.068f, 0.115f};
    std::uint32_t rng = 0x73B19E45u;
    float lp = 0.f, bp = 0.f;

    for (std::uint32_t i = 0; i < frames; ++i) {
        const float t = static_cast<float>(i) / kSr;
        const float u = t / kDur;
        // Soft silky film-peel air swish (0..220ms)
        rng = rng * 1664525u + 1013904223u;
        const float n = static_cast<float>(static_cast<std::int32_t>(rng >> 8)) * (1.f / 8388608.f);
        lp += (n - lp) * (0.08f + 0.18f * u);
        bp += (lp - bp) * 0.05f;
        const float swishEnv = std::sin(std::min(1.f, t / 0.22f) * 3.14159265f) * 0.16f;
        float sL = (lp - bp) * swishEnv;
        float sR = sL * 0.96f;

        for (int k = 0; k < 3; ++k) {
            if (t < starts[k]) continue;
            const float dt = t - starts[k];
            const float env = std::min(1.f, dt / 0.006f) * std::exp(-dt * 12.5f);
            const float osc = std::sin(kTwoPi * notes[k] * dt) * 0.78f
                            + std::sin(kTwoPi * notes[k] * 2.f * dt) * 0.22f;
            const float pan = (k == 0) ? 0.90f : (k == 2 ? 1.10f : 1.0f);
            sL += osc * env * 0.21f * pan;
            sR += osc * env * 0.21f * (2.f - pan);
        }
        const float tail = std::clamp((kDur - t) / 0.03f, 0.f, 1.f);
        pcm[i * 2 + 0] = toPcm16(sL * tail);
        pcm[i * 2 + 1] = toPcm16(sR * tail);
    }
    return wav;
}

// 5. LiveArea film peel close / fold back: silky reverse peel-up sweep + descending glassy drop (~240 ms)
std::vector<unsigned char> buildPeelCloseSfx() {
    constexpr std::uint32_t kSr = 44100;
    constexpr float kDur = 0.24f;
    const std::uint32_t frames = static_cast<std::uint32_t>(kSr * kDur);
    auto wav = makeWavBuffer(kSr, frames);
    auto* pcm = reinterpret_cast<std::int16_t*>(wav.data() + 44);
    float ph = 0.f;
    std::uint32_t rng = 0x19C4A27Bu;
    float lp = 0.f;

    for (std::uint32_t i = 0; i < frames; ++i) {
        const float t = static_cast<float>(i) / kSr;
        const float u = t / kDur;
        rng = rng * 1664525u + 1013904223u;
        const float n = static_cast<float>(static_cast<std::int32_t>(rng >> 8)) * (1.f / 8388608.f);
        lp += (n - lp) * (0.24f - 0.16f * u);
        const float swish = (n - lp) * std::sin(u * 3.14159265f) * 0.11f;

        const float f = 980.f * std::exp(-t * 5.8f) + 320.f;
        ph += kTwoPi * f / kSr;
        const float env = std::min(1.f, t / 0.005f) * std::exp(-t * 16.5f);
        const float tone = (std::sin(ph) * 0.74f + std::sin(ph * 1.5f) * 0.18f) * env * 0.30f;
        const float tail = std::clamp((kDur - t) / 0.025f, 0.f, 1.f);
        pcm[i * 2 + 0] = toPcm16((swish + tone) * tail);
        pcm[i * 2 + 1] = toPcm16((swish + tone * 0.96f) * tail);
    }
    return wav;
}

// 9. Soft cushioned bubble bump sound when hitting page boundary (~78 ms)
std::vector<unsigned char> buildBounceSfx() {
    constexpr std::uint32_t kSr = 44100;
    constexpr float kDur = 0.078f;
    const std::uint32_t frames = static_cast<std::uint32_t>(kSr * kDur);
    auto wav = makeWavBuffer(kSr, frames);
    auto* pcm = reinterpret_cast<std::int16_t*>(wav.data() + 44);
    float ph = 0.f;
    for (std::uint32_t i = 0; i < frames; ++i) {
        const float t = static_cast<float>(i) / kSr;
        const float f = 225.f + 45.f * std::exp(-t * 48.f);
        ph += kTwoPi * f / kSr;
        const float att = (t < 0.005f) ? (0.5f - 0.5f * std::cos(3.14159265f * t / 0.005f)) : 1.f;
        const float env = att * std::exp(-t * 46.f);
        const float tail = std::clamp((kDur - t) / 0.012f, 0.f, 1.f);
        const float s = std::sin(ph) * env * tail * 0.26f;
        pcm[i * 2 + 0] = toPcm16(s);
        pcm[i * 2 + 1] = toPcm16(s);
    }
    return wav;
}

// 6. Launch Start button: iconic warm luminous Vita LiveArea start chord (~380 ms)
std::vector<unsigned char> buildLaunchSfx() {
    constexpr std::uint32_t kSr = 44100;
    constexpr float kDur = 0.38f;
    const std::uint32_t frames = static_cast<std::uint32_t>(kSr * kDur);
    auto wav = makeWavBuffer(kSr, frames);
    auto* pcm = reinterpret_cast<std::int16_t*>(wav.data() + 44);
    const float chord[4] = {523.25f, 659.25f, 783.99f, 1174.66f}; // Cmaj9 sparkle
    const float starts[4] = {0.000f, 0.024f, 0.050f, 0.078f};

    for (std::uint32_t i = 0; i < frames; ++i) {
        const float t = static_cast<float>(i) / kSr;
        float sL = 0.f, sR = 0.f;
        for (int n = 0; n < 4; ++n) {
            if (t < starts[n]) continue;
            const float dt = t - starts[n];
            const float env = std::min(1.f, dt / 0.008f) * std::exp(-dt * 9.5f);
            const float osc = std::sin(kTwoPi * chord[n] * dt) * 0.76f
                            + std::sin(kTwoPi * chord[n] * 2.f * dt) * 0.18f
                            + std::sin(kTwoPi * chord[n] * 3.f * dt) * 0.06f;
            const float pan = (n & 1) ? 1.07f : 0.93f;
            sL += osc * env * 0.19f * pan;
            sR += osc * env * 0.19f * (2.f - pan);
        }
        const float tail = std::clamp((kDur - t) / 0.04f, 0.f, 1.f);
        pcm[i * 2 + 0] = toPcm16(sL * tail);
        pcm[i * 2 + 1] = toPcm16(sR * tail);
    }
    return wav;
}

// 7. Cancel: soft low muted water drop (~95 ms)
std::vector<unsigned char> buildCancelSfx() {
    constexpr std::uint32_t kSr = 44100;
    constexpr float kDur = 0.095f;
    const std::uint32_t frames = static_cast<std::uint32_t>(kSr * kDur);
    auto wav = makeWavBuffer(kSr, frames);
    auto* pcm = reinterpret_cast<std::int16_t*>(wav.data() + 44);
    float ph = 0.f;

    for (std::uint32_t i = 0; i < frames; ++i) {
        const float t = static_cast<float>(i) / kSr;
        const float f = 480.f - 140.f * (t / kDur);
        ph += kTwoPi * f / kSr;
        const float env = std::min(1.f, t / 0.003f) * std::exp(-t * 36.f);
        const float tail = std::clamp((kDur - t) / 0.012f, 0.f, 1.f);
        const float s = std::sin(ph) * env * tail * 0.34f;
        pcm[i * 2 + 0] = toPcm16(s);
        pcm[i * 2 + 1] = toPcm16(s);
    }
    return wav;
}

// 8. Cartridge mount confirmation: bright glassy double-bell (~250 ms)
std::vector<unsigned char> buildMountSfx() {
    constexpr std::uint32_t kSr = 44100;
    constexpr float kDur = 0.25f;
    const std::uint32_t frames = static_cast<std::uint32_t>(kSr * kDur);
    auto wav = makeWavBuffer(kSr, frames);
    auto* pcm = reinterpret_cast<std::int16_t*>(wav.data() + 44);

    for (std::uint32_t i = 0; i < frames; ++i) {
        const float t = static_cast<float>(i) / kSr;
        float sL = 0.f, sR = 0.f;
        {
            const float env = std::min(1.f, t / 0.004f) * std::exp(-t * 18.f);
            const float o = std::sin(kTwoPi * 659.25f * t) * 0.78f + std::sin(kTwoPi * 1318.5f * t) * 0.22f;
            sL += o * env * 0.28f;
            sR += o * env * 0.25f;
        }
        if (t >= 0.055f) {
            const float dt = t - 0.055f;
            const float env = std::min(1.f, dt / 0.004f) * std::exp(-dt * 14.f);
            const float o = std::sin(kTwoPi * 987.77f * dt) * 0.78f + std::sin(kTwoPi * 1975.53f * dt) * 0.22f;
            sL += o * env * 0.24f;
            sR += o * env * 0.28f;
        }
        const float tail = std::clamp((kDur - t) / 0.02f, 0.f, 1.f);
        pcm[i * 2 + 0] = toPcm16(sL * tail);
        pcm[i * 2 + 1] = toPcm16(sR * tail);
    }
    return wav;
}

// Dreamy, seamless 16-second PS Vita LiveArea-inspired ambient electric-piano/pad loop
// (22050 Hz 16-bit stereo ~1.4 MB in RAM, generated asynchronously off core 0).
std::vector<unsigned char> buildVitaAmbientLoopWav() {
    constexpr std::uint32_t kSr = 22050;
    constexpr float kLoopDur = 16.0f;
    const std::uint32_t frames = static_cast<std::uint32_t>(kSr * kLoopDur);
    auto wav = makeWavBuffer(kSr, frames);
    auto* pcm = reinterpret_cast<std::int16_t*>(wav.data() + 44);

    // 4 dreamy bars of 4 seconds each: Cmaj9 -> Fmaj7 -> Am9 -> G6sus4
    static constexpr float kChords[4][4] = {
        {130.81f, 246.94f, 293.66f, 329.63f}, // C3, B3, D4, E4
        {174.61f, 261.63f, 329.63f, 392.00f}, // F3, C4, E4, G4
        {110.00f, 246.94f, 261.63f, 329.63f}, // A2, B3, C4, E4
        {196.00f, 261.63f, 293.66f, 329.63f}, // G3, C4, D4, E4
    };
    // Gentle glassy Rhodes sparkle melody notes (one every 2 seconds)
    static constexpr float kBellNotes[8] = {
        523.25f, 659.25f, 587.33f, 783.99f,
        659.25f, 523.25f, 587.33f, 493.88f
    };

    // Keep exact integer cycles over 16s for click-free loop boundaries
    auto quantizeLoopHz = [](float hz) -> float {
        return std::round(hz * kLoopDur) / kLoopDur;
    };

    float qChords[4][4]{};
    for (int c = 0; c < 4; ++c)
        for (int n = 0; n < 4; ++n)
            qChords[c][n] = quantizeLoopHz(kChords[c][n]);

    for (std::uint32_t i = 0; i < frames; ++i) {
        const float t = static_cast<float>(i) / kSr;
        const float barPos = t / 4.0f;
        const int bar = std::clamp(static_cast<int>(barPos), 0, 3);
        const float localT = t - bar * 4.0f;
        // Smooth cosine crossfade envelope per 4s bar
        const float barEnv = 0.5f - 0.5f * std::cos(kTwoPi * (localT / 4.0f));
        const float padLift = 0.35f + 0.65f * std::pow(barEnv, 0.55f);

        // Warm air pad chord
        float padL = 0.f, padR = 0.f;
        const float shimmer = 0.5f + 0.5f * std::sin(kTwoPi * (t / 8.0f));
        for (int n = 0; n < 4; ++n) {
            const float f = qChords[bar][n];
            const float w = std::sin(kTwoPi * f * t) * 0.72f
                          + std::sin(kTwoPi * f * 2.f * t) * (0.14f + 0.08f * shimmer);
            const float pan = (n & 1) ? 0.58f : 0.42f;
            padL += w * pan;
            padR += w * (1.f - pan);
        }
        padL *= padLift * 0.14f;
        padR *= padLift * 0.14f;

        // Soft Rhodes bell chime every 2s
        const int bellIdx = std::clamp(static_cast<int>(t / 2.0f), 0, 7);
        const float bellDt = t - bellIdx * 2.0f;
        const float bellEnv = std::min(1.f, bellDt / 0.025f) * std::exp(-bellDt * 1.95f);
        const float bf = kBellNotes[bellIdx];
        const float bell = (std::sin(kTwoPi * bf * bellDt) * 0.80f
                          + std::sin(kTwoPi * bf * 2.f * bellDt) * 0.16f) * bellEnv * 0.13f;
        const float bellPan = (bellIdx & 1) ? 0.64f : 0.36f;

        // Loop boundary micro-smoothing (first/last 30 ms)
        float seam = 1.f;
        if (t < 0.03f) seam = t / 0.03f;
        else if (kLoopDur - t < 0.03f) seam = (kLoopDur - t) / 0.03f;

        const float sL = (padL + bell * bellPan) * seam;
        const float sR = (padR + bell * (1.f - bellPan)) * seam;
        pcm[i * 2 + 0] = toPcm16(sL);
        pcm[i * 2 + 1] = toPcm16(sR);
    }
    return wav;
}

} // namespace

bool VitaAudio::start() {
    m_openJob = std::async(std::launch::async, []() {
        pinAudioWorker();
        return SDL_InitSubSystem(SDL_INIT_AUDIO) >= 0 &&
               Mix_OpenAudio(44100, MIX_DEFAULT_FORMAT, 2, 4096) >= 0;
    });
    return true;
}

void VitaAudio::onDeviceOpened() {
    Mix_AllocateChannels(8);
    m_open = true;
    Mix_Volume(-1, MIX_MAX_VOLUME * m_soundVolume / 100);
    Mix_HookMusicFinished(onVitaMusicFinished);

    auto loadChunk = [this](const char* name, const std::vector<unsigned char>& wav) {
        if (wav.empty()) return;
        if (SDL_RWops* rw = SDL_RWFromConstMem(wav.data(), static_cast<int>(wav.size()))) {
            if (Mix_Chunk* c = Mix_LoadWAV_RW(rw, 1)) {
                m_chunks.emplace_back(name, c);
            }
        }
    };

    loadChunk("move",       buildMoveSfx());
    loadChunk("bounce",     buildBounceSfx());
    loadChunk("select",     buildSelectSfx());
    loadChunk("page",       buildPageSfx());
    loadChunk("peel_open",  buildPeelOpenSfx());
    loadChunk("peel_close", buildPeelCloseSfx());
    loadChunk("launch",     buildLaunchSfx());
    loadChunk("cancel",     buildCancelSfx());
    loadChunk("mount",      buildMountSfx());

    // Prepare BGM off the main render core (scan custom PS Vita music dir + synthesize fallback ambient loop)
    m_musicPrepJob = std::async(std::launch::async, []() {
        pinAudioWorker();
        LoadedMusic out;
        std::error_code ec;
        if (std::filesystem::exists(kVitaMusicDir, ec)) {
            for (const auto& entry : std::filesystem::directory_iterator(kVitaMusicDir, ec)) {
                if (!entry.is_regular_file()) continue;
                const std::string ext = entry.path().extension().string();
                if (ext == ".mp3" || ext == ".ogg" || ext == ".wav" ||
                    ext == ".MP3" || ext == ".OGG" || ext == ".WAV") {
                    out.customTracks.push_back(entry.path().string());
                }
            }
            std::sort(out.customTracks.begin(), out.customTracks.end());
        }
        if (out.customTracks.empty()) {
            out.ambientLoopWav = buildVitaAmbientLoopWav();
        }
        return out;
    });
}

void VitaAudio::loadTrackData(std::vector<unsigned char> bytes, int loops, int fadeMs) {
    if (!m_open) return;
    Mix_HookMusicFinished(nullptr);
    Mix_HaltMusic();
    Mix_HookMusicFinished(onVitaMusicFinished);
    g_vitaTrackEnded.store(false, std::memory_order_release);

    if (m_currentMusic) {
        Mix_FreeMusic(m_currentMusic);
        m_currentMusic = nullptr;
    }
    m_activeTrackData = std::move(bytes);
    if (!m_activeTrackData.empty()) {
        if (SDL_RWops* rw = SDL_RWFromConstMem(m_activeTrackData.data(),
                                               static_cast<int>(m_activeTrackData.size()))) {
            m_currentMusic = Mix_LoadMUS_RW(rw, 1);
        }
    }
    m_isPlaying = (m_currentMusic != nullptr);
    if (m_currentMusic) {
        Mix_VolumeMusic(MIX_MAX_VOLUME * m_musicVolume / 100);
        Mix_FadeInMusic(m_currentMusic, loops, fadeMs);
        if (m_sysPaused) Mix_PauseMusic();
    }
}

void VitaAudio::startNextTrack() {
    if (!m_open || !m_musicEnabled) return;
    if (!m_customTracks.empty()) {
        if (m_trackReadJob.valid()) return;
        const std::string path = m_customTracks[m_customTrackIdx % m_customTracks.size()];
        m_customTrackIdx = (m_customTrackIdx + 1) % m_customTracks.size();
        m_trackReadJob = std::async(std::launch::async, [path]() {
            pinAudioWorker();
            return readBinaryFile(path);
        });
    } else if (!m_ambientWav.empty()) {
        // Infinite seamless loop of the synthesized PS Vita ambient pad
        loadTrackData(m_ambientWav, -1, 900);
    }
}

void VitaAudio::update() {
    if (m_openJob.valid()) {
        if (m_openJob.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
        if (m_openJob.get()) onDeviceOpened();
    }
    if (!m_open) return;

    if (m_musicPrepJob.valid() &&
        m_musicPrepJob.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        LoadedMusic lm = m_musicPrepJob.get();
        m_customTracks = std::move(lm.customTracks);
        m_ambientWav = std::move(lm.ambientLoopWav);
        if (m_musicEnabled && !m_isPlaying) {
            startNextTrack();
        }
    }

    if (m_trackReadJob.valid() &&
        m_trackReadJob.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        auto bytes = m_trackReadJob.get();
        if (m_musicEnabled && !bytes.empty()) {
            loadTrackData(std::move(bytes), 1, 700);
        }
    }

    if (m_musicEnabled && !m_customTracks.empty() &&
        g_vitaTrackEnded.exchange(false, std::memory_order_acq_rel)) {
        m_isPlaying = false;
        startNextTrack();
    }
}

void VitaAudio::setMusicEnabled(bool on, int volume) {
    m_musicEnabled = on;
    m_musicVolume = std::clamp(volume, 0, 100);
    if (!m_open) return;
    Mix_VolumeMusic(MIX_MAX_VOLUME * m_musicVolume / 100);
    if (!on) {
        Mix_HookMusicFinished(nullptr);
        Mix_HaltMusic();
        Mix_HookMusicFinished(onVitaMusicFinished);
        m_isPlaying = false;
        g_vitaTrackEnded.store(false, std::memory_order_release);
    } else if (!m_isPlaying) {
        startNextTrack();
    }
}

void VitaAudio::setSoundsEnabled(bool on, int volume) {
    m_soundsEnabled = on;
    m_soundVolume = std::clamp(volume, 0, 100);
    if (m_open) {
        Mix_Volume(-1, MIX_MAX_VOLUME * m_soundVolume / 100);
    }
}

void VitaAudio::play(const char* sound) {
    if (!m_open || !m_soundsEnabled || !sound) return;
    for (const auto& [name, chunk] : m_chunks) {
        if (name == sound) {
            Mix_PlayChannel(-1, chunk, 0);
            return;
        }
    }
}

void VitaAudio::fadeOut(int ms) {
    m_musicEnabled = false;
    if (m_open && m_isPlaying) {
        Mix_FadeOutMusic(ms);
    }
}

void VitaAudio::pause() {
    m_sysPaused = true;
    if (m_open) Mix_PauseMusic();
}

void VitaAudio::resume() {
    m_sysPaused = false;
    if (m_open && m_musicEnabled) Mix_ResumeMusic();
}

void VitaAudio::stop() {
    if (m_openJob.valid() && m_openJob.get()) m_open = true;
    if (!m_open) return;
    if (m_musicPrepJob.valid()) m_musicPrepJob.wait();
    if (m_trackReadJob.valid()) m_trackReadJob.wait();
    Mix_HookMusicFinished(nullptr);
    Mix_HaltMusic();
    Mix_HaltChannel(-1);
    if (m_currentMusic) {
        Mix_FreeMusic(m_currentMusic);
        m_currentMusic = nullptr;
    }
    m_activeTrackData.clear();
    m_ambientWav.clear();
    for (auto& [_, chunk] : m_chunks) {
        Mix_FreeChunk(chunk);
    }
    m_chunks.clear();
    Mix_CloseAudio();
    m_open = false;
    m_isPlaying = false;
}

} // namespace psvita
