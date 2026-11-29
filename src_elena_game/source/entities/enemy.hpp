#pragma once

#include "core/assets.hpp"
#include "core/types.hpp"
#include "level/level.hpp"
#include <SDL.h>

enum class EnemyType {
    ChompyBear,
    SpikyBunny,
    ShadowKitty,
    FlyingBat
};

struct Enemy {
    EnemyType type = EnemyType::ChompyBear;
    RectF box{0, 0, 52, 64};
    Vec2 vel{0, 0};
    float patrolMinX = 0.0f;
    float patrolMaxX = 0.0f;
    float homeY = 0.0f;

    bool alive = true;
    bool facingRight = false;
    bool onGround = false;
    bool actionActive = false;

    float aiTimer = 0.0f;
    float actionTimer = 0.0f;
    float defeatTimer = 0.0f;
    float hitFlashTimer = 0.0f;

    // Animacion procedimental (Squash & Stretch)
    float scaleX = 1.0f;
    float scaleY = 1.0f;
    float rotation = 0.0f;

    void init(const EnemySpawn& sp, int tileSize);
    void update(float dt, const RectF& playerBox, const Level& level);
    void defeat(float knockDirX = 0.0f);
    void render(SDL_Renderer* r, AssetManager& assets, float camX, float camY, float timeSec) const;
};
