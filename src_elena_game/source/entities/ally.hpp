#pragma once

#include "core/assets.hpp"
#include "core/types.hpp"
#include "level/level.hpp"
#include <SDL.h>

enum class AllyType {
    HoneyBear,
    Elephant,
    TinyChick
};

struct Ally {
    AllyType type = AllyType::HoneyBear;
    RectF box{0, 0, 64, 84};
    float homeY = 0.0f;

    bool activated = false; // Elephant checkpoint lit, or Tiny Chick gift delivered
    float animTimer = 0.0f;
    float actionTimer = 0.0f; // Honey Bear launch pose / Elephant water splash burst

    // Animacion procedimental (Squash & Stretch)
    float scaleX = 1.0f;
    float scaleY = 1.0f;
    float rotation = 0.0f;

    void init(const AllySpawn& sp, int tileSize);
    void update(float dt);
    void triggerSquashStretch(float sx, float sy, float rot = 0.0f);
    void render(SDL_Renderer* r, AssetManager& assets, float camX, float camY, float timeSec) const;
};
