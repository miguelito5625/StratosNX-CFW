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
    int drawH = (type == ItemType::MilkBottle) ? 46 : 38;
    int drawW = (tex.h > 0) ? (tex.w * drawH / tex.h) : drawH;

    SDL_Rect dst{
        static_cast<int>(box.centerX() - camX - drawW * 0.5f),
        static_cast<int>(box.centerY() - camY - drawH * 0.5f + bob),
        drawW, drawH
    };
    SDL_RenderCopy(r, tex.tex, nullptr, &dst);
}
