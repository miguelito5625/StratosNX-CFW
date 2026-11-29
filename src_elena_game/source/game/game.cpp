#include "game/game.hpp"
#include "core/storage.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

bool Game::init(SDL_Renderer* renderer) {
    m_renderer = renderer;
    if (!m_assets.init(renderer)) return false;
    m_input.init();

    Storage::loadSettings(m_settings);
    m_assets.setMusicVolume(m_settings.musicVolume);
    m_assets.setSfxVolume(m_settings.sfxVolume);
    m_input.setVibrationEnabled(m_settings.vibration);

    m_hasSave = Storage::hasSaveFile();
    m_screen = GameScreen::Title;
    m_menuCursor = 0;
    m_assets.playMusic("bgm_menu", -1);

    return true;
}

void Game::shutdown() {
    m_input.shutdown();
    m_assets.shutdown();
}

void Game::startNewGame() {
    SaveData fresh{};
    loadLevel1(false, fresh);
    saveProgress();
    m_screen = GameScreen::Playing;
    m_assets.playMusic("bgm_level1", -1);
}

void Game::continueFromSave() {
    SaveData saved{};
    if (!Storage::loadSave(saved)) {
        startNewGame();
        return;
    }
    loadLevel1(true, saved);
    m_screen = GameScreen::Playing;
    m_assets.playMusic("bgm_level1", -1);
}

void Game::loadLevel1(bool useSaveData, const SaveData& save) {
    m_level.loadFromJson("romfs:/levels/level1.json");
    m_particles.clear();

    m_checkpointPos = m_level.spawnPos();
    m_hasCheckpoint = false;
    m_stars = 0;
    m_cotton = 0;
    m_score = 0;
    int startHearts = 4;

    if (useSaveData) {
        m_stars = save.stars;
        m_cotton = save.cotton;
        m_score = save.score;
        startHearts = std::clamp(static_cast<int>(save.hearts), 1, 4);
        if (save.hasCheckpoint) {
            m_checkpointPos = Vec2{save.checkpointX, save.checkpointY};
            m_hasCheckpoint = true;
        }
    }

    m_player.reset(m_checkpointPos.x, m_checkpointPos.y, startHearts);

    // Populate enemies
    m_enemies.clear();
    for (const auto& sp : m_level.enemySpawns()) {
        Enemy e;
        e.init(sp, m_level.tileSize());
        m_enemies.push_back(e);
    }

    // Populate allies
    m_allies.clear();
    for (const auto& sp : m_level.allySpawns()) {
        Ally a;
        a.init(sp, m_level.tileSize());
        if (m_hasCheckpoint && a.type == AllyType::Elephant &&
            std::fabs(a.box.x - m_checkpointPos.x) < 120.0f) {
            a.activated = true;
        }
        m_allies.push_back(a);
    }

    // Populate items
    m_items.clear();
    int idx = 0;
    for (const auto& sp : m_level.itemSpawns()) {
        CollectibleItem it;
        it.type = (sp.type == "milk") ? ItemType::MilkBottle
                : (sp.type == "cotton") ? ItemType::CottonFluff
                : ItemType::StarCoin;
        it.box = RectF{
            static_cast<float>(sp.tx * m_level.tileSize() + 6),
            static_cast<float>(sp.ty * m_level.tileSize() + 6),
            36.0f, 36.0f
        };
        it.bobPhase = static_cast<float>(idx++) * 0.65f;
        m_items.push_back(it);
    }

    m_camLookAhead = m_player.isFacingRight() ? 105.0f : -105.0f;
    m_camX = std::clamp(m_player.hitbox().centerX() + m_camLookAhead - SCREEN_W * 0.45f,
                        0.0f, std::max(0.0f, m_level.pixelWidth() - SCREEN_W));
    m_camY = 0.0f;
    m_hitstopTimer = 0.0f;
    m_shakeTimer = 0.0f;
    m_shakeDuration = 0.0f;
    m_shakeMagnitude = 0.0f;
    m_shakeOffsetX = 0.0f;
    m_shakeOffsetY = 0.0f;
    m_victoryDelay = 0.0f;
}

void Game::pollInput() {
    m_input.poll();
}

void Game::triggerHitstop(float durationSec) {
    if (durationSec > m_hitstopTimer) {
        m_hitstopTimer = durationSec;
    }
}

void Game::triggerScreenShake(float magnitude, float durationSec) {
    if (magnitude >= m_shakeMagnitude || m_shakeTimer <= 0.0f) {
        m_shakeMagnitude = magnitude;
        m_shakeDuration = durationSec;
        m_shakeTimer = durationSec;
    }
}

void Game::updateCameraEffects(float dt) {
    if (m_shakeTimer > 0.0f) {
        m_shakeTimer = std::max(0.0f, m_shakeTimer - dt);
        float progress = (m_shakeDuration > 0.0f) ? (m_shakeTimer / m_shakeDuration) : 0.0f;
        float amp = m_shakeMagnitude * progress;
        float rx = (static_cast<float>(std::rand()) / static_cast<float>(RAND_MAX)) * 2.0f - 1.0f;
        float ry = (static_cast<float>(std::rand()) / static_cast<float>(RAND_MAX)) * 2.0f - 1.0f;
        m_shakeOffsetX = rx * amp;
        m_shakeOffsetY = ry * amp;
    } else {
        m_shakeOffsetX = 0.0f;
        m_shakeOffsetY = 0.0f;
        m_shakeMagnitude = 0.0f;
    }
}

void Game::saveProgress() {
    SaveData data{};
    data.levelIndex    = 1;
    data.checkpointX   = m_checkpointPos.x;
    data.checkpointY   = m_checkpointPos.y;
    data.hearts        = m_player.hearts();
    data.stars         = m_stars;
    data.cotton        = m_cotton;
    data.score         = m_score;
    data.hasCheckpoint = m_hasCheckpoint ? 1u : 0u;
    if (Storage::writeSave(data)) {
        m_hasSave = true;
    }
}

void Game::update(float dt) {
    m_timeSec += dt;
    m_input.updateRumble(dt);

    switch (m_screen) {
        case GameScreen::Title:         updateTitle(dt); break;
        case GameScreen::Playing:       updatePlaying(dt); break;
        case GameScreen::Paused:        updatePaused(dt); break;
        case GameScreen::Settings:      updateSettings(dt); break;
        case GameScreen::LevelComplete: updateLevelComplete(dt); break;
        case GameScreen::GameOver:      updateGameOver(dt); break;
    }

    m_input.consumePressed();
}

void Game::updateTitle(float) {
    const auto& in = m_input.state();
    constexpr int ITEMS = 4;

    if (in.upPressed) {
        do { m_menuCursor = (m_menuCursor + ITEMS - 1) % ITEMS; }
        while (m_menuCursor == 1 && !m_hasSave);
        m_assets.playSfx("sfx_ui_move");
    } else if (in.downPressed) {
        do { m_menuCursor = (m_menuCursor + 1) % ITEMS; }
        while (m_menuCursor == 1 && !m_hasSave);
        m_assets.playSfx("sfx_ui_move");
    }

    if (in.confirmPressed) {
        m_assets.playSfx("sfx_ui_select");
        if (m_menuCursor == 0) {
            startNewGame();
        } else if (m_menuCursor == 1 && m_hasSave) {
            continueFromSave();
        } else if (m_menuCursor == 2) {
            m_settingsReturn = GameScreen::Title;
            m_settingsCursor = 0;
            m_screen = GameScreen::Settings;
        } else if (m_menuCursor == 3) {
            m_shouldQuit = true;
        }
    }
}

void Game::updatePlaying(float dt) {
    const auto& in = m_input.state();

    if (in.pausePressed && !m_player.isVictory()) {
        m_assets.playSfx("sfx_ui_select");
        m_pauseCursor = 0;
        m_screen = GameScreen::Paused;
        return;
    }

    updateCameraEffects(dt);

    // Hitstop: congela brevemente las entidades (35-45 ms) al conectar golpes o recibir dano
    if (m_hitstopTimer > 0.0f) {
        m_hitstopTimer = std::max(0.0f, m_hitstopTimer - dt);
        m_particles.update(dt * 0.25f);
        return;
    }

    m_player.update(dt, in, m_level, m_assets, m_input, m_particles);
    m_particles.update(dt);

    // If victory animation is playing, wait briefly then open LevelComplete screen
    if (m_player.isVictory()) {
        m_victoryDelay += dt;
        if (m_victoryDelay > 1.7f) {
            m_endCursor = 0;
            m_screen = GameScreen::LevelComplete;
        }
        return;
    }

    // Pit fall check
    if (m_player.hitbox().top() > m_level.pixelHeight() + 60.0f) {
        m_player.takeDamage(0.0f, m_assets, m_input, m_particles);
        if (m_player.isDead()) {
            m_endCursor = 0;
            m_screen = GameScreen::GameOver;
            return;
        } else {
            m_player.reset(m_checkpointPos.x, m_checkpointPos.y - 16.0f, m_player.hearts());
        }
    }

    RectF pBox = m_player.hitbox();
    RectF atkBox = m_player.attackBox();

    // Update & check enemies
    for (auto& e : m_enemies) {
        e.update(dt, pBox, m_level);
        if (!e.alive) continue;

        bool hitByRattle = m_player.isAttacking() && atkBox.intersects(e.box);
        bool stomped = (!hitByRattle) &&
                       pBox.intersects(e.box) &&
                       m_player.velocity().y > 80.0f &&
                       (pBox.bottom() - e.box.top()) < 26.0f;

        if (hitByRattle || stomped) {
            float knockDir = (e.box.centerX() >= pBox.centerX()) ? 1.0f : -1.0f;
            e.defeat(knockDir);
            if (stomped) m_player.applyBounce(-430.0f);
            m_score += 150;
            m_assets.playSfx("sfx_enemy_defeat");
            m_input.rumble(0.45f, 0.11f);
            triggerHitstop(0.040f);
            triggerScreenShake(6.5f, 0.15f);
            m_particles.spawnFluffBurst(e.box.centerX(), e.box.centerY(), 20);
            m_particles.spawnSparkles(e.box.centerX(), e.box.centerY(), 10, SDL_Color{255, 240, 120, 255});
            m_particles.spawnText(e.box.centerX(), e.box.top() - 10.0f, "+150", SDL_Color{255, 240, 120, 255});

            // Drop collectible cotton fluff!
            CollectibleItem drop;
            drop.type = ItemType::CottonFluff;
            drop.box = RectF{e.box.centerX() - 18.0f, e.box.centerY() - 18.0f, 36.0f, 36.0f};
            drop.vel = Vec2{(pBox.centerX() < e.box.centerX()) ? 70.0f : -70.0f, -310.0f};
            drop.hasPhysics = true;
            m_items.push_back(drop);
        } else if (pBox.intersects(e.box)) {
            float knockDir = (pBox.centerX() < e.box.centerX()) ? -1.0f : 1.0f;
            if (m_player.takeDamage(knockDir, m_assets, m_input, m_particles)) {
                triggerHitstop(0.045f);
                triggerScreenShake(9.5f, 0.22f);
                if (m_player.isDead()) {
                    m_endCursor = 0;
                    m_screen = GameScreen::GameOver;
                    return;
                }
            }
        }
    }

    // Update & check allies
    for (auto& a : m_allies) {
        a.update(dt);

        if (a.type == AllyType::HoneyBear) {
            if (a.actionTimer <= 0.0f && pBox.intersects(a.box)) {
                a.actionTimer = 0.65f;
                a.triggerSquashStretch(0.82f, 1.24f, 0.0f);
                m_player.applyBounce(-940.0f);
                m_assets.playSfx("sfx_bounce");
                m_input.rumble(0.55f, 0.16f);
                triggerScreenShake(4.0f, 0.12f);
                m_particles.spawnSparkles(a.box.centerX(), a.box.top(), 14, SDL_Color{255, 215, 100, 255});
                m_particles.spawnText(a.box.centerX(), a.box.top() - 28.0f, "IMPULSO!", SDL_Color{255, 235, 110, 255});
            }
        } else if (a.type == AllyType::Elephant) {
            if (!a.activated && std::fabs(pBox.centerX() - a.box.centerX()) < 88.0f &&
                std::fabs(pBox.bottom() - a.box.bottom()) < 90.0f) {
                a.activated = true;
                a.actionTimer = 1.2f;
                a.triggerSquashStretch(1.18f, 0.84f, -3.0f);
                m_checkpointPos = Vec2{a.box.x, a.box.bottom() - 78.0f};
                m_hasCheckpoint = true;
                saveProgress();
                m_assets.playSfx("sfx_checkpoint");
                m_input.rumble(0.35f, 0.14f);
                m_particles.spawnWaterSplash(a.box.right() - 10.0f, a.box.top() + 26.0f, 24);
                m_particles.spawnText(a.box.centerX(), a.box.top() - 28.0f, "CHECKPOINT GUARDADO!", SDL_Color{130, 245, 255, 255});
            }
            if (a.actionTimer > 0.0f && static_cast<int>(a.actionTimer * 20.0f) % 4 == 0) {
                m_particles.spawnWaterSplash(a.box.right() - 10.0f, a.box.top() + 26.0f, 4);
            }
        } else if (a.type == AllyType::TinyChick) {
            if (!a.activated && std::fabs(pBox.centerX() - a.box.centerX()) < 130.0f) {
                a.activated = true;
                a.triggerSquashStretch(0.86f, 1.18f, 6.0f);
                CollectibleItem gift;
                gift.type = (m_player.hearts() < m_player.maxHearts()) ? ItemType::MilkBottle : ItemType::StarCoin;
                gift.box = RectF{a.box.centerX() - 18.0f, a.box.bottom(), 36.0f, 36.0f};
                gift.vel = Vec2{0.0f, -140.0f};
                gift.hasPhysics = true;
                m_items.push_back(gift);
                m_assets.playSfx("sfx_coin");
                m_particles.spawnSparkles(a.box.centerX(), a.box.centerY(), 10, SDL_Color{255, 245, 160, 255});
                m_particles.spawnText(a.box.centerX(), a.box.top() - 18.0f, "REGALO DE TINY CHICK!", SDL_Color{255, 240, 140, 255});
            }
        }
    }

    // Update & collect items
    for (auto& it : m_items) {
        it.update(dt, m_level);
        if (it.collected) continue;
        if (pBox.intersects(it.box)) {
            it.collected = true;
            if (it.type == ItemType::StarCoin) {
                m_stars++;
                m_score += 100;
                m_assets.playSfx("sfx_coin");
                m_particles.spawnSparkles(it.box.centerX(), it.box.centerY(), 8, SDL_Color{255, 232, 95, 255});
                m_particles.spawnText(it.box.centerX(), it.box.top() - 8.0f, "+100");
            } else if (it.type == ItemType::MilkBottle) {
                m_player.heal(1);
                m_score += 150;
                m_assets.playSfx("sfx_milk");
                m_particles.spawnSparkles(it.box.centerX(), it.box.centerY(), 12, SDL_Color{255, 160, 200, 255});
                m_particles.spawnText(it.box.centerX(), it.box.top() - 10.0f, "+1 VIDA!", SDL_Color{255, 150, 195, 255});
            } else if (it.type == ItemType::CottonFluff) {
                m_cotton++;
                m_score += 200;
                m_assets.playSfx("sfx_cotton");
                m_particles.spawnFluffBurst(it.box.centerX(), it.box.centerY(), 8);
                m_particles.spawnText(it.box.centerX(), it.box.top() - 8.0f, "+ALGODON!", SDL_Color{255, 255, 255, 255});
            }
        }
    }

    // Check Goal Flag
    if (pBox.intersects(m_level.goalRect())) {
        m_player.setVictory();
        m_score += 500;
        saveProgress();
        m_assets.stopMusic();
        m_assets.playSfx("sfx_victory");
        m_input.rumble(0.6f, 0.25f);
        m_particles.spawnSparkles(m_level.goalRect().centerX(), m_level.goalRect().top() + 30.0f, 26, SDL_Color{255, 235, 110, 255});
        m_particles.spawnText(m_level.goalRect().centerX(), m_level.goalRect().top() - 20.0f, "NIVEL COMPLETADO!", SDL_Color{255, 245, 120, 255});
    }

    // Camara inteligente con lerp suave y look-ahead horizontal respetando los limites del Nivel 1
    float desiredLookAhead = m_player.isFacingRight() ? 105.0f : -105.0f;
    m_camLookAhead = lerpf(m_camLookAhead, desiredLookAhead, dt * 4.5f);

    float maxCamX = std::max(0.0f, m_level.pixelWidth() - static_cast<float>(SCREEN_W));
    float targetCamX = std::clamp(pBox.centerX() + m_camLookAhead - static_cast<float>(SCREEN_W) * 0.45f,
                                  0.0f, maxCamX);
    m_camX = lerpf(m_camX, targetCamX, dt * 6.8f);

    float maxCamY = std::max(0.0f, m_level.pixelHeight() - static_cast<float>(SCREEN_H));
    float targetCamY = std::clamp(pBox.centerY() - static_cast<float>(SCREEN_H) * 0.55f,
                                  0.0f, maxCamY);
    m_camY = lerpf(m_camY, targetCamY, dt * 6.0f);
}

void Game::updatePaused(float) {
    const auto& in = m_input.state();
    constexpr int ITEMS = 4;

    if (in.pausePressed || in.cancelPressed) {
        m_assets.playSfx("sfx_ui_select");
        m_screen = GameScreen::Playing;
        return;
    }

    if (in.upPressed) {
        m_pauseCursor = (m_pauseCursor + ITEMS - 1) % ITEMS;
        m_assets.playSfx("sfx_ui_move");
    } else if (in.downPressed) {
        m_pauseCursor = (m_pauseCursor + 1) % ITEMS;
        m_assets.playSfx("sfx_ui_move");
    }

    if (in.confirmPressed) {
        m_assets.playSfx("sfx_ui_select");
        if (m_pauseCursor == 0) {
            m_screen = GameScreen::Playing;
        } else if (m_pauseCursor == 1) {
            startNewGame();
        } else if (m_pauseCursor == 2) {
            m_settingsReturn = GameScreen::Paused;
            m_settingsCursor = 0;
            m_screen = GameScreen::Settings;
        } else if (m_pauseCursor == 3) {
            m_hasSave = Storage::hasSaveFile();
            m_menuCursor = 0;
            m_screen = GameScreen::Title;
            m_assets.playMusic("bgm_menu", -1);
        }
    }
}

void Game::updateSettings(float) {
    const auto& in = m_input.state();
    constexpr int ITEMS = 4;

    if (in.upPressed) {
        m_settingsCursor = (m_settingsCursor + ITEMS - 1) % ITEMS;
        m_assets.playSfx("sfx_ui_move");
    } else if (in.downPressed) {
        m_settingsCursor = (m_settingsCursor + 1) % ITEMS;
        m_assets.playSfx("sfx_ui_move");
    }

    int delta = 0;
    if (in.leftPressed) delta = -10;
    else if (in.rightPressed) delta = 10;

    if (delta != 0) {
        if (m_settingsCursor == 0) {
            m_settings.musicVolume = std::clamp(m_settings.musicVolume + delta, 0, 100);
            m_assets.setMusicVolume(m_settings.musicVolume);
            m_assets.playSfx("sfx_ui_move");
        } else if (m_settingsCursor == 1) {
            m_settings.sfxVolume = std::clamp(m_settings.sfxVolume + delta, 0, 100);
            m_assets.setSfxVolume(m_settings.sfxVolume);
            m_assets.playSfx("sfx_ui_move");
        } else if (m_settingsCursor == 2) {
            m_settings.vibration = !m_settings.vibration;
            m_input.setVibrationEnabled(m_settings.vibration);
            m_assets.playSfx("sfx_ui_select");
            if (m_settings.vibration) m_input.rumble(0.45f, 0.12f);
        }
    }

    if (in.confirmPressed) {
        if (m_settingsCursor == 2) {
            m_settings.vibration = !m_settings.vibration;
            m_input.setVibrationEnabled(m_settings.vibration);
            m_assets.playSfx("sfx_ui_select");
            if (m_settings.vibration) m_input.rumble(0.45f, 0.12f);
        } else if (m_settingsCursor == 3) {
            Storage::writeSettings(m_settings);
            m_assets.playSfx("sfx_ui_select");
            m_screen = m_settingsReturn;
        }
    } else if (in.cancelPressed) {
        Storage::writeSettings(m_settings);
        m_assets.playSfx("sfx_ui_select");
        m_screen = m_settingsReturn;
    }
}

void Game::updateLevelComplete(float) {
    const auto& in = m_input.state();
    if (in.upPressed || in.downPressed) {
        m_endCursor = 1 - m_endCursor;
        m_assets.playSfx("sfx_ui_move");
    }
    if (in.confirmPressed) {
        m_assets.playSfx("sfx_ui_select");
        if (m_endCursor == 0) {
            startNewGame();
        } else {
            m_hasSave = Storage::hasSaveFile();
            m_menuCursor = 0;
            m_screen = GameScreen::Title;
            m_assets.playMusic("bgm_menu", -1);
        }
    }
}

void Game::updateGameOver(float) {
    const auto& in = m_input.state();
    if (in.upPressed || in.downPressed) {
        m_endCursor = 1 - m_endCursor;
        m_assets.playSfx("sfx_ui_move");
    }
    if (in.confirmPressed) {
        m_assets.playSfx("sfx_ui_select");
        if (m_endCursor == 0) {
            if (m_hasCheckpoint) {
                SaveData tmp{};
                tmp.hasCheckpoint = 1;
                tmp.checkpointX = m_checkpointPos.x;
                tmp.checkpointY = m_checkpointPos.y;
                tmp.hearts = 4;
                tmp.stars = m_stars;
                tmp.cotton = m_cotton;
                tmp.score = m_score;
                loadLevel1(true, tmp);
                m_screen = GameScreen::Playing;
            } else {
                startNewGame();
            }
        } else {
            m_hasSave = Storage::hasSaveFile();
            m_menuCursor = 0;
            m_screen = GameScreen::Title;
            m_assets.playMusic("bgm_menu", -1);
        }
    }
}

void Game::drawPanel(int x, int y, int w, int h, SDL_Color fill, SDL_Color border) {
    SDL_SetRenderDrawBlendMode(m_renderer, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(m_renderer, fill.r, fill.g, fill.b, fill.a);
    SDL_Rect rc{x, y, w, h};
    SDL_RenderFillRect(m_renderer, &rc);

    SDL_SetRenderDrawColor(m_renderer, border.r, border.g, border.b, border.a);
    SDL_Rect b1{x, y, w, h};
    SDL_Rect b2{x + 2, y + 2, w - 4, h - 4};
    SDL_RenderDrawRect(m_renderer, &b1);
    SDL_RenderDrawRect(m_renderer, &b2);
}

void Game::render() {
    SDL_SetRenderDrawColor(m_renderer, 140, 210, 255, 255);
    SDL_RenderClear(m_renderer);

    switch (m_screen) {
        case GameScreen::Title:
            renderTitle();
            break;
        case GameScreen::Playing:
            renderWorld();
            renderHud();
            break;
        case GameScreen::Paused:
            renderWorld();
            renderHud();
            renderPaused();
            break;
        case GameScreen::Settings:
            if (m_settingsReturn == GameScreen::Paused) {
                renderWorld();
                renderHud();
            } else {
                renderTitle();
            }
            renderSettings();
            break;
        case GameScreen::LevelComplete:
            renderWorld();
            renderHud();
            renderLevelComplete();
            break;
        case GameScreen::GameOver:
            renderWorld();
            renderHud();
            renderGameOver();
            break;
    }

    SDL_RenderPresent(m_renderer);
}

void Game::renderTitle() {
    TextureEntry bg = m_assets.getTexture("title_bg");
    if (bg.tex) {
        SDL_FRect full{0.0f, 0.0f, static_cast<float>(SCREEN_W), static_cast<float>(SCREEN_H)};
        SDL_RenderCopyExF(m_renderer, bg.tex, nullptr, &full, 0.0, nullptr, SDL_FLIP_NONE);
    }

    // Decorative title banner
    drawPanel(70, 48, 820, 142, SDL_Color{255, 244, 250, 232}, SDL_Color{242, 120, 170, 255});
    m_assets.drawText("Elena a Través del", 480, 62, 42, SDL_Color{235, 76, 138, 255}, true, true);
    m_assets.drawText("Mundo de Peluche", 480, 114, 48, SDL_Color{255, 178, 40, 255}, true, true);

    // Menu box
    drawPanel(120, 235, 500, 340, SDL_Color{42, 30, 62, 210}, SDL_Color{255, 190, 218, 255});

    const char* labels[4] = {
        "Iniciar Partida",
        "Continuar",
        "Ajustes",
        "Salir"
    };

    for (int i = 0; i < 4; ++i) {
        int by = 266 + i * 72;
        bool disabled = (i == 1 && !m_hasSave);
        bool selected = (i == m_menuCursor);

        if (selected) {
            drawPanel(146, by - 6, 448, 56, SDL_Color{255, 120, 172, 235}, SDL_Color{255, 242, 150, 255});
        }
        SDL_Color col = disabled ? SDL_Color{150, 142, 165, 180}
                      : selected ? SDL_Color{255, 255, 255, 255}
                                 : SDL_Color{248, 235, 245, 255};
        std::string txt = selected ? (std::string("> ") + labels[i] + " <") : std::string(labels[i]);
        m_assets.drawText(txt, 370, by + 6, 30, col, true, true);
    }

    // Bottom hint bar
    drawPanel(70, 626, 740, 52, SDL_Color{32, 24, 50, 190}, SDL_Color{255, 210, 230, 210});
    m_assets.drawText("D-Pad / Stick: Navegar   |   (A) Seleccionar   |   Nintendo Switch Homebrew",
                      440, 640, 20, SDL_Color{255, 245, 220, 255}, true, false);
}

void Game::renderWorld() {
    float renderCamX = m_camX + m_shakeOffsetX;
    float renderCamY = m_camY + m_shakeOffsetY;

    m_level.renderBackground(m_renderer, renderCamX, m_timeSec);
    m_level.renderTiles(m_renderer, m_assets, renderCamX, renderCamY, m_timeSec);

    for (const auto& a : m_allies) {
        a.render(m_renderer, m_assets, renderCamX, renderCamY, m_timeSec);
    }
    for (const auto& it : m_items) {
        it.render(m_renderer, m_assets, renderCamX, renderCamY, m_timeSec);
    }
    for (const auto& e : m_enemies) {
        e.render(m_renderer, m_assets, renderCamX, renderCamY, m_timeSec);
    }

    m_player.render(m_renderer, m_assets, renderCamX, renderCamY);
    m_particles.render(m_renderer, m_assets, renderCamX, renderCamY);
}

void Game::renderHud() {
    drawPanel(16, 14, SCREEN_W - 32, 62, SDL_Color{34, 24, 54, 185}, SDL_Color{255, 195, 220, 230});

    // 4 Hearts
    TextureEntry hFull  = m_assets.getTexture("heart_full");
    TextureEntry hEmpty = m_assets.getTexture("heart_empty");
    for (int i = 0; i < m_player.maxHearts(); ++i) {
        SDL_Texture* tex = (i < m_player.hearts()) ? hFull.tex : hEmpty.tex;
        if (tex) {
            SDL_FRect dst{32.0f + static_cast<float>(i * 42), 27.0f, 36.0f, 36.0f};
            SDL_RenderCopyExF(m_renderer, tex, nullptr, &dst, 0.0, nullptr, SDL_FLIP_NONE);
        }
    }

    // Star coins
    TextureEntry star = m_assets.getTexture("star_coin");
    if (star.tex) {
        SDL_FRect dst{240.0f, 28.0f, 34.0f, 34.0f};
        SDL_RenderCopyExF(m_renderer, star.tex, nullptr, &dst, 0.0, nullptr, SDL_FLIP_NONE);
    }
    char buf[64];
    std::snprintf(buf, sizeof(buf), "x %d", m_stars);
    m_assets.drawText(buf, 282, 30, 26, SDL_Color{255, 236, 110, 255}, false, true);

    // Cotton fluff
    TextureEntry cotton = m_assets.getTexture("item_cotton");
    if (cotton.tex) {
        SDL_FRect dst{395.0f, 28.0f, 34.0f, 34.0f};
        SDL_RenderCopyExF(m_renderer, cotton.tex, nullptr, &dst, 0.0, nullptr, SDL_FLIP_NONE);
    }
    std::snprintf(buf, sizeof(buf), "x %d", m_cotton);
    m_assets.drawText(buf, 438, 30, 26, SDL_Color{255, 255, 255, 255}, false, true);

    // Score
    std::snprintf(buf, sizeof(buf), "PUNTOS: %05d", m_score);
    m_assets.drawText(buf, 580, 30, 26, SDL_Color{255, 210, 235, 255}, false, true);

    // Level name + pause hint
    m_assets.drawText(m_level.name(), 910, 22, 20, SDL_Color{215, 245, 255, 255}, false, true);
    m_assets.drawText("[+] Pausa  [Y/X] Sonaja  [A/B] Saltar", 910, 48, 16, SDL_Color{235, 225, 245, 220}, false, false);
}

void Game::renderPaused() {
    SDL_SetRenderDrawBlendMode(m_renderer, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(m_renderer, 18, 12, 32, 160);
    SDL_Rect dim{0, 0, SCREEN_W, SCREEN_H};
    SDL_RenderFillRect(m_renderer, &dim);

    drawPanel(390, 145, 500, 430, SDL_Color{42, 30, 64, 242}, SDL_Color{255, 190, 220, 255});
    m_assets.drawText("PAUSA", 640, 168, 44, SDL_Color{255, 228, 120, 255}, true, true);

    const char* labels[4] = {
        "Reanudar",
        "Reiniciar Nivel",
        "Ajustes",
        "Volver al Menú Principal"
    };
    for (int i = 0; i < 4; ++i) {
        int by = 248 + i * 74;
        bool sel = (i == m_pauseCursor);
        if (sel) {
            drawPanel(420, by - 6, 440, 56, SDL_Color{245, 112, 166, 235}, SDL_Color{255, 242, 150, 255});
        }
        m_assets.drawText(labels[i], 640, by + 6, 28, SDL_Color{255, 255, 255, 255}, true, true);
    }
}

void Game::renderSettings() {
    SDL_SetRenderDrawBlendMode(m_renderer, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(m_renderer, 18, 12, 32, 170);
    SDL_Rect dim{0, 0, SCREEN_W, SCREEN_H};
    SDL_RenderFillRect(m_renderer, &dim);

    drawPanel(250, 100, 780, 520, SDL_Color{42, 30, 64, 246}, SDL_Color{255, 190, 220, 255});
    m_assets.drawText("AJUSTES", 640, 122, 42, SDL_Color{255, 228, 120, 255}, true, true);

    char l0[64], l1[64], l2[64];
    std::snprintf(l0, sizeof(l0), "Volumen Música:  < %d%% >", m_settings.musicVolume);
    std::snprintf(l1, sizeof(l1), "Volumen SFX:     < %d%% >", m_settings.sfxVolume);
    std::snprintf(l2, sizeof(l2), "Vibración:       < %s >", m_settings.vibration ? "Activada" : "Desactivada");
    const char* rows[4] = { l0, l1, l2, "Guardar y Volver" };

    for (int i = 0; i < 4; ++i) {
        int by = 198 + i * 68;
        bool sel = (i == m_settingsCursor);
        if (sel) {
            drawPanel(290, by - 6, 700, 54, SDL_Color{245, 112, 166, 235}, SDL_Color{255, 242, 150, 255});
        }
        m_assets.drawText(rows[i], 640, by + 6, 28, SDL_Color{255, 255, 255, 255}, true, true);
    }

    // Controls summary box
    drawPanel(290, 486, 700, 108, SDL_Color{28, 20, 44, 220}, SDL_Color{185, 165, 220, 220});
    m_assets.drawText("CONTROLES NINTENDO SWITCH", 640, 496, 20, SDL_Color{255, 230, 130, 255}, true, false);
    m_assets.drawText("Stick Izq / D-Pad: Mover y Agacharse (Abajo + A/B baja puentes)", 640, 526, 18, SDL_Color{240, 238, 250, 255}, true, false);
    m_assets.drawText("(A)/(B): Saltar   |   (Y)/(X): Sonaja Mágica   |   (+): Pausa", 640, 554, 18, SDL_Color{240, 238, 250, 255}, true, false);
}

void Game::renderLevelComplete() {
    SDL_SetRenderDrawBlendMode(m_renderer, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(m_renderer, 20, 14, 38, 165);
    SDL_Rect dim{0, 0, SCREEN_W, SCREEN_H};
    SDL_RenderFillRect(m_renderer, &dim);

    drawPanel(320, 140, 640, 440, SDL_Color{46, 32, 70, 245}, SDL_Color{255, 225, 120, 255});
    m_assets.drawText("¡NIVEL 1 COMPLETADO!", 640, 168, 42, SDL_Color{255, 232, 105, 255}, true, true);

    char stats[128];
    std::snprintf(stats, sizeof(stats), "Puntaje: %d   |   Estrellas: %d   |   Algodón: %d", m_score, m_stars, m_cotton);
    m_assets.drawText(stats, 640, 246, 24, SDL_Color{255, 245, 250, 255}, true, true);

    TextureEntry vic = m_assets.getTexture("elena_victory");
    if (vic.tex) {
        SDL_FRect dst{590.0f, 290.0f, 100.0f, 100.0f};
        SDL_RenderCopyExF(m_renderer, vic.tex, nullptr, &dst, 0.0, nullptr, SDL_FLIP_NONE);
    }

    const char* opts[2] = { "Jugar de Nuevo", "Volver al Menú Principal" };
    for (int i = 0; i < 2; ++i) {
        int by = 415 + i * 68;
        if (i == m_endCursor) {
            drawPanel(390, by - 6, 500, 54, SDL_Color{245, 112, 166, 235}, SDL_Color{255, 242, 150, 255});
        }
        m_assets.drawText(opts[i], 640, by + 6, 28, SDL_Color{255, 255, 255, 255}, true, true);
    }
}

void Game::renderGameOver() {
    SDL_SetRenderDrawBlendMode(m_renderer, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(m_renderer, 25, 10, 24, 175);
    SDL_Rect dim{0, 0, SCREEN_W, SCREEN_H};
    SDL_RenderFillRect(m_renderer, &dim);

    drawPanel(340, 170, 600, 380, SDL_Color{48, 24, 52, 245}, SDL_Color{255, 130, 160, 255});
    m_assets.drawText("¡OH NO, ELENA!", 640, 200, 44, SDL_Color{255, 145, 175, 255}, true, true);
    m_assets.drawText("Los peluches malvados te atraparon...", 640, 266, 24, SDL_Color{245, 230, 240, 255}, true, true);

    const char* opts[2] = {
        m_hasCheckpoint ? "Reintentar desde Checkpoint" : "Reintentar Nivel 1",
        "Volver al Menú Principal"
    };
    for (int i = 0; i < 2; ++i) {
        int by = 345 + i * 74;
        if (i == m_endCursor) {
            drawPanel(380, by - 6, 520, 56, SDL_Color{245, 112, 166, 235}, SDL_Color{255, 242, 150, 255});
        }
        m_assets.drawText(opts[i], 640, by + 6, 28, SDL_Color{255, 255, 255, 255}, true, true);
    }
}
