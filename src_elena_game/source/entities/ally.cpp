#include "entities/ally.hpp"

#include <cmath>

void Ally::init(const AllySpawn& sp, int ts) {
    if (sp.type == "elephant") type = AllyType::Elephant;
    else if (sp.type == "tiny_chick") type = AllyType::TinyChick;
    else type = AllyType::HoneyBear;

    float w = 64.0f, h = 88.0f;
    if (type == AllyType::Elephant) { w = 84.0f; h = 76.0f; }
    else if (type == AllyType::TinyChick) { w = 48.0f; h = 48.0f; }

    float px = static_cast<float>(sp.tx * ts);
    float py = static_cast<float>((sp.ty + 2) * ts) - h;
    if (type == AllyType::TinyChick) {
        py = static_cast<float>(sp.ty * ts);
    }

    box = RectF{px, py, w, h};
    homeY = py;
    activated = false;
    animTimer = 0.0f;
    actionTimer = 0.0f;
}

void Ally::update(float dt) {
    animTimer += dt;
    if (actionTimer > 0.0f) actionTimer -= dt;

    if (type == AllyType::TinyChick) {
        box.y = homeY + std::sin(animTimer * 3.4f) * 14.0f;
    }
}

void Ally::render(SDL_Renderer* r, AssetManager& assets, float camX, float camY, float timeSec) const {
    std::string sprite;
    int drawH = 92;

    switch (type) {
        case AllyType::HoneyBear:
            sprite = (actionTimer > 0.0f) ? "ally_honey_launch" : "ally_honey_idle";
            drawH = 102;
            break;
        case AllyType::Elephant:
            sprite = "ally_elephant";
            drawH = 88;
            break;
        case AllyType::TinyChick:
            sprite = activated ? "ally_chick_idle" : "ally_chick_carry";
            drawH = 56;
            break;
    }

    TextureEntry tex = assets.getTexture(sprite);
    if (!tex.tex) return;

    int drawW = (tex.h > 0) ? (tex.w * drawH / tex.h) : drawH;
    int bob = (type == AllyType::HoneyBear && actionTimer <= 0.0f)
                  ? static_cast<int>(std::sin(timeSec * 3.0f) * 2.0f) : 0;

    SDL_Rect dst{
        static_cast<int>(box.centerX() - camX - drawW * 0.5f),
        static_cast<int>(box.bottom() - camY - drawH + 4 + bob),
        drawW, drawH
    };
    SDL_RenderCopy(r, tex.tex, nullptr, &dst);

    // Friendly indicator badge above ally
    if (type == AllyType::HoneyBear) {
        assets.drawText("^ IMPULSO ^",
                        static_cast<int>(box.centerX() - camX),
                        dst.y - 26, 18, SDL_Color{255, 240, 120, 255}, true, true);
    } else if (type == AllyType::Elephant) {
        SDL_Color c = activated ? SDL_Color{120, 240, 255, 255} : SDL_Color{255, 255, 255, 230};
        assets.drawText(activated ? "CHECKPOINT OK!" : "CHECKPOINT",
                        static_cast<int>(box.centerX() - camX),
                        dst.y - 26, 18, c, true, true);
    } else if (type == AllyType::TinyChick && !activated) {
        assets.drawText("REGALO!",
                        static_cast<int>(box.centerX() - camX),
                        dst.y - 22, 17, SDL_Color{255, 230, 130, 255}, true, true);
    }
}
