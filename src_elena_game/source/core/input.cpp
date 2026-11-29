#include "core/input.hpp"

#include <cmath>
#include <cstring>

void InputManager::init() {
    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    padInitializeDefault(&m_pad);

    Result rc = hidInitializeVibrationDevices(m_vibHandles, 2, HidNpadIdType_Handheld, HidNpadStyleTag_NpadHandheld);
    if (R_FAILED(rc)) {
        rc = hidInitializeVibrationDevices(m_vibHandles, 2, HidNpadIdType_No1, HidNpadStyleTag_NpadFullKey);
    }
    m_vibReady = R_SUCCEEDED(rc);
}

void InputManager::shutdown() {
    stopRumble();
}

void InputManager::setVibrationEnabled(bool enabled) {
    m_vibEnabled = enabled;
    if (!m_vibEnabled) {
        stopRumble();
    }
}

void InputManager::rumble(float intensity, float durationSec) {
    if (!m_vibReady || !m_vibEnabled) return;
    HidVibrationValue val{};
    val.amp_low  = intensity * 0.65f;
    val.freq_low = 160.0f;
    val.amp_high = intensity * 0.45f;
    val.freq_high = 320.0f;
    hidSendVibrationValue(m_vibHandles[0], &val);
    hidSendVibrationValue(m_vibHandles[1], &val);
    m_vibTimer = durationSec;
}

void InputManager::stopRumble() {
    if (!m_vibReady) return;
    HidVibrationValue zero{};
    zero.amp_low = 0.0f;
    zero.freq_low = 160.0f;
    zero.amp_high = 0.0f;
    zero.freq_high = 320.0f;
    hidSendVibrationValue(m_vibHandles[0], &zero);
    hidSendVibrationValue(m_vibHandles[1], &zero);
    m_vibTimer = 0.0f;
}

void InputManager::updateRumble(float dt) {
    if (m_vibTimer > 0.0f) {
        m_vibTimer -= dt;
        if (m_vibTimer <= 0.0f) {
            stopRumble();
        }
    }
}

void InputManager::poll() {
    padUpdate(&m_pad);
    u64 kDown = padGetButtonsDown(&m_pad);
    u64 kHeld = padGetButtons(&m_pad);
    HidAnalogStickState stick = padGetStickPos(&m_pad, 0);

    constexpr float DEADZONE = 0.28f;
    float sx = static_cast<float>(stick.x) / 32767.0f;
    float sy = static_cast<float>(stick.y) / 32767.0f;

    bool stickLeft  = sx < -DEADZONE;
    bool stickRight = sx >  DEADZONE;
    bool stickUp    = sy >  0.55f;
    bool stickDown  = sy < -0.55f;

    m_state.leftHeld  = (kHeld & HidNpadButton_Left)  || stickLeft;
    m_state.rightHeld = (kHeld & HidNpadButton_Right) || stickRight;
    m_state.upHeld    = (kHeld & HidNpadButton_Up)    || stickUp;
    m_state.downHeld  = (kHeld & HidNpadButton_Down)  || stickDown;

    if (kHeld & HidNpadButton_Left) {
        m_state.moveX = -1.0f;
    } else if (kHeld & HidNpadButton_Right) {
        m_state.moveX = 1.0f;
    } else if (std::fabs(sx) > DEADZONE) {
        m_state.moveX = sx;
    } else {
        m_state.moveX = 0.0f;
    }

    // Latch edge-triggered presses so fixed-timestep substeps never miss an input
    m_state.upPressed      = m_state.upPressed      || (kDown & HidNpadButton_Up)    || (stickUp    && !m_prevStickUp);
    m_state.downPressed    = m_state.downPressed    || (kDown & HidNpadButton_Down)  || (stickDown  && !m_prevStickDown);
    m_state.leftPressed    = m_state.leftPressed    || (kDown & HidNpadButton_Left)  || (stickLeft  && !m_prevStickLeft);
    m_state.rightPressed   = m_state.rightPressed   || (kDown & HidNpadButton_Right) || (stickRight && !m_prevStickRight);

    m_state.jumpPressed    = m_state.jumpPressed    || ((kDown & (HidNpadButton_A | HidNpadButton_B)) != 0);
    m_state.jumpHeld       = (kHeld & (HidNpadButton_A | HidNpadButton_B)) != 0;
    m_state.attackPressed  = m_state.attackPressed  || ((kDown & (HidNpadButton_Y | HidNpadButton_X)) != 0);
    m_state.confirmPressed = m_state.confirmPressed || ((kDown & HidNpadButton_A) != 0);
    m_state.cancelPressed  = m_state.cancelPressed  || ((kDown & HidNpadButton_B) != 0);
    m_state.pausePressed   = m_state.pausePressed   || ((kDown & HidNpadButton_Plus) != 0);

    m_prevStickUp = stickUp;
    m_prevStickDown = stickDown;
    m_prevStickLeft = stickLeft;
    m_prevStickRight = stickRight;
}

void InputManager::consumePressed() {
    m_state.upPressed = false;
    m_state.downPressed = false;
    m_state.leftPressed = false;
    m_state.rightPressed = false;
    m_state.jumpPressed = false;
    m_state.attackPressed = false;
    m_state.confirmPressed = false;
    m_state.cancelPressed = false;
    m_state.pausePressed = false;
}

void InputManager::update(float dt) {
    updateRumble(dt);
    poll();
}
