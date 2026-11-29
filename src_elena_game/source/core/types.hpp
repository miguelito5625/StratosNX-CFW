#pragma once

#include <cstdint>
#include <string>

constexpr int SCREEN_W = 1280;
constexpr int SCREEN_H = 720;
constexpr float FIXED_DT = 1.0f / 60.0f;
constexpr float MAX_FRAME_DT = 0.05f;

inline float lerpf(float a, float b, float t) {
    if (t < 0.0f) t = 0.0f;
    if (t > 1.0f) t = 1.0f;
    return a + (b - a) * t;
}

struct Vec2 {
    float x = 0.0f;
    float y = 0.0f;
};

struct RectF {
    float x = 0.0f;
    float y = 0.0f;
    float w = 0.0f;
    float h = 0.0f;

    bool intersects(const RectF& o) const {
        return x < o.x + o.w && x + w > o.x &&
               y < o.y + o.h && y + h > o.y;
    }

    float left() const { return x; }
    float right() const { return x + w; }
    float top() const { return y; }
    float bottom() const { return y + h; }
    float centerX() const { return x + w * 0.5f; }
    float centerY() const { return y + h * 0.5f; }
};

enum class GameScreen {
    Title,
    Playing,
    Paused,
    Settings,
    LevelComplete,
    GameOver
};

struct SettingsData {
    int musicVolume = 80;   // 0..100
    int sfxVolume   = 90;   // 0..100
    bool vibration  = true; // HD Rumble ON/OFF
};

struct SaveData {
    uint32_t magic       = 0x454C4E41; // "ELNA"
    uint32_t version     = 1;
    int32_t  levelIndex  = 1;
    float    checkpointX = 144.0f;
    float    checkpointY = 480.0f;
    int32_t  hearts      = 4;
    int32_t  stars       = 0;
    int32_t  cotton      = 0;
    int32_t  score       = 0;
    uint32_t hasCheckpoint = 0;
};
