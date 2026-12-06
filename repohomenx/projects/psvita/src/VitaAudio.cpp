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

// Web Audio API BiquadFilterNode (type="bandpass") exact Audio EQ Cookbook implementation
struct BiquadBandpass {
    float z1 = 0.f, z2 = 0.f;
    float process(float x, float freqHz, float q, float sampleRate) {
        const float clampedF = std::clamp(freqHz, 20.f, sampleRate * 0.45f);
        const float w0 = kTwoPi * clampedF / sampleRate;
        const float cosW0 = std::cos(w0);
        const float alpha = std::sin(w0) / (2.f * std::max(0.1f, q));
        const float a0Inv = 1.f / (1.f + alpha);
        const float b0 = alpha * a0Inv;
        const float b2 = -alpha * a0Inv;
        const float a1 = (-2.f * cosW0) * a0Inv;
        const float a2 = (1.f - alpha) * a0Inv;
        const float y = b0 * x + z1;
        z1 = (-a1 * y) + z2;
        z2 = b2 * x - a2 * y;
        return y;
    }
};

inline float expRamp(float v0, float v1, float t, float t0, float t1) {
    if (t <= t0) return v0;
    if (t >= t1) return v1;
    const float u = (t - t0) / (t1 - t0);
    return v0 * std::pow(v1 / v0, u);
}

// 1. HTML playCursorMove(): crisp crystalline PS Vita cursor click (sine 880 -> 1180 Hz, 65 ms)
std::vector<unsigned char> buildMoveSfx() {
    constexpr std::uint32_t kSr = 44100;
    constexpr float kDur = 0.065f;
    const std::uint32_t frames = static_cast<std::uint32_t>(kSr * kDur);
    auto wav = makeWavBuffer(kSr, frames);
    auto* pcm = reinterpret_cast<std::int16_t*>(wav.data() + 44);
    float ph = 0.f;

    for (std::uint32_t i = 0; i < frames; ++i) {
        const float t = static_cast<float>(i) / kSr;
        const float freq = expRamp(880.f, 1180.f, t, 0.f, 0.045f);
        ph += kTwoPi * freq / kSr;

        float env = 0.f;
        if (t < 0.008f) {
            env = 0.001f + (0.055f - 0.001f) * (t / 0.008f);
        } else if (t < 0.060f) {
            env = expRamp(0.055f, 0.0008f, t, 0.008f, 0.060f);
        }
        const float s = std::sin(ph) * env * 4.2f; // scaled for balanced SDL_mixer headroom
        pcm[i * 2 + 0] = toPcm16(s);
        pcm[i * 2 + 1] = toPcm16(s);
    }
    return wav;
}

// 2. HTML playNotice() (used for select/confirm): bright 660 Hz -> 880 Hz double sine chime
std::vector<unsigned char> buildSelectSfx() {
    constexpr std::uint32_t kSr = 44100;
    constexpr float kDur = 0.255f;
    const std::uint32_t frames = static_cast<std::uint32_t>(kSr * kDur);
    auto wav = makeWavBuffer(kSr, frames);
    auto* pcm = reinterpret_cast<std::int16_t*>(wav.data() + 44);
    constexpr float kFreqs[2]  = {660.f, 880.f};
    constexpr float kStarts[2] = {0.000f, 0.075f};

    for (std::uint32_t i = 0; i < frames; ++i) {
        const float t = static_cast<float>(i) / kSr;
        float sL = 0.f, sR = 0.f;
        for (int n = 0; n < 2; ++n) {
            const float dt = t - kStarts[n];
            if (dt < 0.f || dt > 0.17f) continue;
            float env = 0.f;
            if (dt < 0.015f) env = 0.001f + (0.09f - 0.001f) * (dt / 0.015f);
            else if (dt < 0.16f) env = expRamp(0.09f, 0.0008f, dt, 0.015f, 0.16f);
            const float o = std::sin(kTwoPi * kFreqs[n] * dt) * env * 3.8f;
            sL += o * (n == 0 ? 0.96f : 1.04f);
            sR += o * (n == 0 ? 1.04f : 0.96f);
        }
        pcm[i * 2 + 0] = toPcm16(sL);
        pcm[i * 2 + 1] = toPcm16(sR);
    }
    return wav;
}

// 3. HTML playPageSwitch(): smooth upward vertical page glide (sine 340 -> 510 Hz, 150 ms)
std::vector<unsigned char> buildPageSfx() {
    constexpr std::uint32_t kSr = 44100;
    constexpr float kDur = 0.150f;
    const std::uint32_t frames = static_cast<std::uint32_t>(kSr * kDur);
    auto wav = makeWavBuffer(kSr, frames);
    auto* pcm = reinterpret_cast<std::int16_t*>(wav.data() + 44);
    float ph = 0.f;

    for (std::uint32_t i = 0; i < frames; ++i) {
        const float t = static_cast<float>(i) / kSr;
        const float freq = expRamp(340.f, 510.f, t, 0.f, 0.120f);
        ph += kTwoPi * freq / kSr;

        float env = 0.f;
        if (t < 0.020f) env = 0.001f + (0.075f - 0.001f) * (t / 0.020f);
        else if (t < 0.140f) env = expRamp(0.075f, 0.0008f, t, 0.020f, 0.140f);
        const float s = std::sin(ph) * env * 4.0f;
        pcm[i * 2 + 0] = toPcm16(s);
        pcm[i * 2 + 1] = toPcm16(s);
    }
    return wav;
}

// 4. HTML playBubbleLaunch(): resonant water-bubble pop (480->1260->920 Hz) + rising 3D spin whoosh (bandpass 320->1950 Hz, Q=2.4)
std::vector<unsigned char> buildPeelOpenSfx() {
    constexpr std::uint32_t kSr = 44100;
    constexpr float kDur = 0.520f;
    const std::uint32_t frames = static_cast<std::uint32_t>(kSr * kDur);
    auto wav = makeWavBuffer(kSr, frames);
    auto* pcm = reinterpret_cast<std::int16_t*>(wav.data() + 44);
    float popPh = 0.f;
    std::uint32_t rng = 0x73B19E45u;
    BiquadBandpass bpL, bpR;

    for (std::uint32_t i = 0; i < frames; ++i) {
        const float t = static_cast<float>(i) / kSr;

        // 1) Initial resonant bubble droplet pop (0..210 ms)
        float pop = 0.f;
        if (t < 0.210f) {
            const float f = (t < 0.090f)
                ? expRamp(480.f, 1260.f, t, 0.f, 0.090f)
                : expRamp(1260.f, 920.f, t, 0.090f, 0.160f);
            popPh += kTwoPi * f / kSr;
            float env = 0.f;
            if (t < 0.018f) env = 0.001f + (0.16f - 0.001f) * (t / 0.018f);
            else if (t < 0.200f) env = expRamp(0.16f, 0.0008f, t, 0.018f, 0.200f);
            pop = std::sin(popPh) * env * 3.4f;
        }

        // 2) Rising bandpass whoosh synchronized with the 2 full 3D spins (0.030..0.510 s)
        float whooshL = 0.f, whooshR = 0.f;
        if (t >= 0.030f && t < 0.510f) {
            const float wt = t - 0.030f;
            const float u = std::clamp(wt / 0.480f, 0.f, 1.f);
            rng = rng * 1664525u + 1013904223u;
            const float nL = (static_cast<float>(static_cast<std::int32_t>(rng >> 8)) * (1.f / 8388608.f)) * std::sin(u * 3.14159265f);
            rng = rng * 1664525u + 1013904223u;
            const float nR = (static_cast<float>(static_cast<std::int32_t>(rng >> 8)) * (1.f / 8388608.f)) * std::sin(u * 3.14159265f);

            const float bpFreq = expRamp(320.f, 1950.f, t, 0.040f, 0.440f);
            const float fL = bpL.process(nL, bpFreq, 2.4f, static_cast<float>(kSr));
            const float fR = bpR.process(nR, bpFreq, 2.4f, static_cast<float>(kSr));

            float wEnv = 0.f;
            if (t < 0.220f) wEnv = 0.001f + (0.12f - 0.001f) * ((t - 0.030f) / 0.190f);
            else if (t < 0.480f) wEnv = expRamp(0.12f, 0.0008f, t, 0.220f, 0.480f);
            whooshL = fL * wEnv * 5.2f;
            whooshR = fR * wEnv * 5.2f;
        }

        const float tail = std::clamp((kDur - t) / 0.015f, 0.f, 1.f);
        pcm[i * 2 + 0] = toPcm16((pop + whooshL) * tail);
        pcm[i * 2 + 1] = toPcm16((pop + whooshR) * tail);
    }
    return wav;
}

// 5. HTML playPeelClose(): silky downward peel/fold bandpass whoosh (1600 -> 380 Hz, Q=1.6, 280 ms)
std::vector<unsigned char> buildPeelCloseSfx() {
    constexpr std::uint32_t kSr = 44100;
    constexpr float kDur = 0.285f;
    const std::uint32_t frames = static_cast<std::uint32_t>(kSr * kDur);
    auto wav = makeWavBuffer(kSr, frames);
    auto* pcm = reinterpret_cast<std::int16_t*>(wav.data() + 44);
    std::uint32_t rng = 0x19C4A27Bu;
    BiquadBandpass bpL, bpR;

    for (std::uint32_t i = 0; i < frames; ++i) {
        const float t = static_cast<float>(i) / kSr;
        const float u = std::clamp(t / 0.280f, 0.f, 1.f);
        rng = rng * 1664525u + 1013904223u;
        const float nL = (static_cast<float>(static_cast<std::int32_t>(rng >> 8)) * (1.f / 8388608.f)) * (1.f - u);
        rng = rng * 1664525u + 1013904223u;
        const float nR = (static_cast<float>(static_cast<std::int32_t>(rng >> 8)) * (1.f / 8388608.f)) * (1.f - u);

        const float bpFreq = expRamp(1600.f, 380.f, t, 0.f, 0.260f);
        const float fL = bpL.process(nL, bpFreq, 1.6f, static_cast<float>(kSr));
        const float fR = bpR.process(nR, bpFreq, 1.6f, static_cast<float>(kSr));

        float env = 0.f;
        if (t < 0.030f) env = 0.001f + (0.14f - 0.001f) * (t / 0.030f);
        else if (t < 0.280f) env = expRamp(0.14f, 0.001f, t, 0.030f, 0.280f);

        const float tail = std::clamp((kDur - t) / 0.012f, 0.f, 1.f);
        pcm[i * 2 + 0] = toPcm16(fL * env * 4.8f * tail);
        pcm[i * 2 + 1] = toPcm16(fR * env * 4.8f * tail);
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

// 6. Launch Start button: HTML playNotice() crisp PS Vita double chime (660 Hz -> 880 Hz)
std::vector<unsigned char> buildLaunchSfx() {
    return buildSelectSfx();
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
