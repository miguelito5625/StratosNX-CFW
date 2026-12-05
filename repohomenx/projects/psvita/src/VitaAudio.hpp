#pragma once

#include <atomic>
#include <future>
#include <string>
#include <utility>
#include <vector>

struct _Mix_Music;
struct Mix_Chunk;

namespace psvita {

// Self-contained PS Vita LiveArea audio engine.
// Synthesizes crisp, authentic glassy/watery PS Vita SFX directly in RAM (zero SD I/O)
// and supports both custom BGM tracks from sdmc:/switch/SwitchU/sounds/psvita/music/
// and an optional synthesized dreamy PS Vita-inspired ambient pad loop.
class VitaAudio {
public:
    bool start();
    void stop();
    void update();

    void setMusicEnabled(bool on, int volume = 38);
    bool musicEnabled() const { return m_musicEnabled; }
    void setSoundsEnabled(bool on, int volume = 82);
    bool soundsEnabled() const { return m_soundsEnabled; }

    // Plays a named synthesized PS Vita SFX:
    // "move", "bounce", "select", "page", "peel_open", "peel_close", "launch", "cancel", "mount"
    void play(const char* sound);

    void fadeOut(int ms);
    void pause();
    void resume();

private:
    struct LoadedMusic {
        std::vector<std::string> customTracks;
        std::vector<unsigned char> ambientLoopWav;
    };

    void onDeviceOpened();
    void startNextTrack();
    void loadTrackData(std::vector<unsigned char> bytes, int loops, int fadeMs);

    bool m_open = false;
    bool m_soundsEnabled = true;
    bool m_musicEnabled = true;
    bool m_sysPaused = false;
    bool m_isPlaying = false;
    int m_musicVolume = 38;
    int m_soundVolume = 82;

    std::future<bool> m_openJob;
    std::future<LoadedMusic> m_musicPrepJob;
    std::future<std::vector<unsigned char>> m_trackReadJob;

    std::vector<std::string> m_customTracks;
    std::size_t m_customTrackIdx = 0;
    std::vector<unsigned char> m_ambientWav;
    std::vector<unsigned char> m_activeTrackData;
    _Mix_Music* m_currentMusic = nullptr;
    std::vector<std::pair<std::string, Mix_Chunk*>> m_chunks;
};

} // namespace psvita
