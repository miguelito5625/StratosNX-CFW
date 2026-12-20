// Host unit test verifying JingleManager enable/disable & immediate stop behavior
// (Requirement 3 & Requirement 5 items 5-6) against the real JingleManager implementation.

#include "JingleManager.hpp"

#include <cassert>
#include <chrono>
#include <iostream>
#include <thread>

// Lightweight host stubs for cards::Audio and nxui::Renderer/Font used by JingleManager.cpp
namespace cards {

bool Audio::start() { m_open = true; return true; }
void Audio::stop() { m_open = false; }
void Audio::update() {}
void Audio::setMusic(bool, int) {}
void Audio::skip(int) {}
std::string Audio::trackName() const { return {}; }
void Audio::setSounds(bool on, int) { m_sounds = on; }
void Audio::play(const char*) {}
void Audio::fadeOut(int) {}
void Audio::pause() {}
void Audio::resume() {}
bool Audio::paused() const { return false; }
void Audio::togglePause() {}
float Audio::duration() const { return 0.f; }
void Audio::spectrum(float*) const {}
void Audio::playTrack(size_t) {}

// Test instrumentation counters
int g_playJingleCalls = 0;
int g_stopJingleCalls = 0;
bool g_jinglePlaying = false;

void Audio::playJinglePcm(std::shared_ptr<std::vector<std::uint8_t>> pcmBuf) {
    if (!m_open) return;
    g_jinglePlaying = false;
    ++g_stopJingleCalls;
    if (!m_sounds || !pcmBuf || pcmBuf->empty()) return;
    m_jinglePcm = std::move(pcmBuf);
    g_jinglePlaying = true;
    ++g_playJingleCalls;
}

void Audio::stopJingle() {
    if (!m_open) return;
    g_jinglePlaying = false;
    m_jinglePcm.reset();
    ++g_stopJingleCalls;
}

bool startNetwork() { return false; }
void threadDone() {}

} // namespace cards

namespace nxui {
Vec2 Font::measure(const std::string& text) const {
    return {static_cast<float>(text.size()) * 10.f, 18.f};
}
void Renderer::drawRoundedRect(const Rect&, const Color&, float) {}
void Renderer::drawRoundedRectOutline(const Rect&, const Color&, float, float) {}
void Renderer::drawLine(const Vec2&, const Vec2&, const Color&, float) {}
void Renderer::drawText(const std::string&, const Vec2&, Font*, const Color&, float) {}
} // namespace nxui

// Friend-free test helper verifying real JingleManager state transitions & stop guarantees.
int main() {
    cards::Audio audio;
    audio.start();
    audio.setSounds(true, 80);

    xciflow::JingleManager jm;
    // 1. Enabled by default to preserve current behavior
    assert(jm.isEnabled() == true);

    jm.start();

    // 2. Simulate an actively playing cartridge sound on Audio channel 0
    auto fakePcm = std::make_shared<std::vector<std::uint8_t>>(4096, 0x2Au);
    audio.playJinglePcm(fakePcm);
    assert(cards::g_jinglePlaying == true);
    const int stopsBefore = cards::g_stopJingleCalls;

    // 3. Disabling cartridge sounds MUST immediately halt active playback
    jm.setEnabled(false, audio);
    assert(jm.isEnabled() == false);
    assert(cards::g_jinglePlaying == false);
    assert(cards::g_stopJingleCalls == stopsBefore + 1);

    // 4. Navigating across cartridges while disabled MUST NOT trigger any playback
    const int playsBefore = cards::g_playJingleCalls;
    jm.onNavigateToCartridge(0x0100152000022000ULL, audio);
    jm.onNavigateToCartridge(0x01007EF00011E000ULL, audio);
    jm.onNavigateToCartridge(0x01006A800016E000ULL, audio);
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    jm.update(1.f / 60.f, audio);
    assert(cards::g_playJingleCalls == playsBefore);
    assert(cards::g_jinglePlaying == false);

    // 5. Re-enabling restores enabled state cleanly without spurious stale playback
    jm.setEnabled(true, audio);
    assert(jm.isEnabled() == true);
    jm.update(1.f / 60.f, audio);
    assert(cards::g_playJingleCalls == playsBefore);

    // 6. Calling stopPlayback while active halts immediately
    audio.playJinglePcm(fakePcm);
    assert(cards::g_jinglePlaying == true);
    jm.stopPlayback(audio);
    assert(cards::g_jinglePlaying == false);

    // 7. Verify resolveBaseTitleId masks low 12 bits properly (XCI update/DLC safety)
    cards::Game mk8{};
    mk8.xciPath = "sdmc:/games/MarioKart8.xci";
    mk8.xciTitleId = 0x0100152000022800ULL;
    assert(xciflow::JingleManager::resolveBaseTitleId(mk8) == 0x0100152000022000ULL);
    assert(xciflow::JingleManager::formatTitleIdHex(0x0100152000022000ULL) == "0100152000022000");

    jm.stop(audio);
    std::cout << "[PASS] ALL XCIFLOW JINGLE TOGGLE & IMMEDIATE STOP TESTS PASSED!\n";
    return 0;
}
