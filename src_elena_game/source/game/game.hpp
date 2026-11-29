#pragma once

#include "core/assets.hpp"
#include "core/input.hpp"
#include "core/types.hpp"
#include "entities/ally.hpp"
#include "entities/enemy.hpp"
#include "entities/item.hpp"
#include "entities/player.hpp"
#include "game/particles.hpp"
#include "level/level.hpp"
#include <SDL.h>
#include <vector>

class Game {
public:
    bool init(SDL_Renderer* renderer);
    void shutdown();

    void pollInput();
    void update(float dt);
    void render();

    bool shouldQuit() const { return m_shouldQuit; }

private:
    void startNewGame();
    void continueFromSave();
    void loadLevel1(bool useSaveData, const SaveData& save);
    void saveProgress();

    void updateTitle(float dt);
    void updatePlaying(float dt);
    void updatePaused(float dt);
    void updateSettings(float dt);
    void updateLevelComplete(float dt);
    void updateGameOver(float dt);

    void renderTitle();
    void renderWorld();
    void renderHud();
    void renderPaused();
    void renderSettings();
    void renderLevelComplete();
    void renderGameOver();

    void drawPanel(int x, int y, int w, int h, SDL_Color fill, SDL_Color border);
    void triggerHitstop(float durationSec);
    void triggerScreenShake(float magnitude, float durationSec);
    void updateCameraEffects(float dt);

    SDL_Renderer* m_renderer = nullptr;
    AssetManager m_assets;
    InputManager m_input;
    ParticleSystem m_particles;

    GameScreen m_screen = GameScreen::Title;
    GameScreen m_settingsReturn = GameScreen::Title;
    SettingsData m_settings;
    bool m_hasSave = false;
    bool m_shouldQuit = false;

    int m_menuCursor = 0;
    int m_pauseCursor = 0;
    int m_settingsCursor = 0;
    int m_endCursor = 0;

    Level m_level;
    Player m_player;
    std::vector<Enemy> m_enemies;
    std::vector<Ally> m_allies;
    std::vector<CollectibleItem> m_items;

    Vec2 m_checkpointPos{144.0f, 480.0f};
    bool m_hasCheckpoint = false;

    int m_stars = 0;
    int m_cotton = 0;
    int m_score = 0;

    float m_camX = 0.0f;
    float m_camY = 0.0f;
    float m_camLookAhead = 105.0f;

    float m_hitstopTimer = 0.0f;
    float m_shakeTimer = 0.0f;
    float m_shakeDuration = 0.0f;
    float m_shakeMagnitude = 0.0f;
    float m_shakeOffsetX = 0.0f;
    float m_shakeOffsetY = 0.0f;

    float m_timeSec = 0.0f;
    float m_victoryDelay = 0.0f;
};
