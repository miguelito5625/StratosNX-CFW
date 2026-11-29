#include "entities/item.hpp"

#include <cmath>

void CollectibleItem::update(float dt, const Level& level) {
    if (collected) return;
    if (hasPhysics) {
        vel.y += 980.0f * dt;
        bool grounded = false;
        level.moveAndCollide(box, vel, dt, grounded, false);
        if (grounded) {
            vel.x *= 0.80f;
            if (std::fabs(vel.x) < 10.0f) vel.x = 0.0f;
        }
    }
}

void CollectibleItem::render(SDL_Renderer* r, AssetManager& assets, float camX, float camY, float timeSec) const {
    if (collected) return;

    std::string sprite = "star_coin";
    if (type == ItemType::MilkBottle) sprite = "item_milk";
    else if (type == ItemType::CottonFluff) sprite = "item_cotton";

    TextureEntry tex = assets.getTexture(sprite);
    if (!tex.tex) return;

    float bob = hasPhysics ? 0.0f : std::sin(timeSec * 3.8f + bobPhase) * 5.0f;
    float pulse = 1.0f + std::sin(timeSec * 4.5f + bobPhase) * 0.04f;
    float baseH = (type == ItemType::MilkBottle) ? 46.0f : 38.0f;
    float baseW = (tex.h > 0) ? (static_cast<float>(tex.w) * baseH / static_cast<float>(tex.h)) : baseH;
    float drawW = baseW * pulse;
    float drawH = baseH * pulse;

    SDL_FRect dst{
        box.centerX() - camX - drawW * 0.5f,
        box.centerY() - camY - drawH * 0.5f + bob,
        drawW, drawH
    };
    SDL_FPoint pivot{ drawW * 0.5f, drawH * 0.5f };
    double angle = hasPhysics ? 0.0 : static_cast<double>(std::sin(timeSec * 2.8f + bobPhase) * 4.5f);
    SDL_RenderCopyExF(r, tex.tex, nullptr, &dst, angle, &pivot, SDL_FLIP_NONE);
}
