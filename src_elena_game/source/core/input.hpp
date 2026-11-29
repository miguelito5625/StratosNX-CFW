#pragma once

#include <switch.h>

struct InputState {
    float moveX = 0.0f;       // -1..1
    bool leftHeld = false;
    bool rightHeld = false;
    bool upHeld = false;
    bool downHeld = false;

    bool upPressed = false;
    bool downPressed = false;
    bool leftPressed = false;
    bool rightPressed = false;

    bool jumpPressed = false;  // A or B
    bool jumpHeld = false;
    bool attackPressed = false; // Y or X
    bool confirmPressed = false; // A
    bool cancelPressed = false;  // B
    bool pausePressed = false;   // Plus
};

class InputManager {
public:
    void init();
    void poll();
    void updateRumble(float dt);
    void consumePressed();
    void update(float dt);
    void shutdown();

    const InputState& state() const { return m_state; }

    void setVibrationEnabled(bool enabled);
    void rumble(float intensity, float durationSec);

private:
    void stopRumble();

    PadState m_pad{};
    InputState m_state{};
    HidVibrationDeviceHandle m_vibHandles[2]{};
    bool m_vibReady = false;
    bool m_vibEnabled = true;
    float m_vibTimer = 0.0f;

    bool m_prevStickUp = false;
    bool m_prevStickDown = false;
    bool m_prevStickLeft = false;
    bool m_prevStickRight = false;
};
