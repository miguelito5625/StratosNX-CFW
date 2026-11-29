#pragma once

#include "core/assets.hpp"
#include "core/types.hpp"
#include "level/level.hpp"
#include <SDL.h>

enum class ItemType {
    StarCoin,
    MilkBottle,
    CottonFluff
};

struct CollectibleItem {
    ItemType type = ItemType::StarCoin;
    RectF box{0, 0, 36, 36};
    Vec2 vel{0, 0};
    bool hasPhysics = false;
    bool collected = false;
    float bobPhase = 0.0f;

    void update(float dt, const Level& level);
    void render(SDL_Renderer* r, AssetManager& assets, float camX, float camY, float timeSec) const;
};
