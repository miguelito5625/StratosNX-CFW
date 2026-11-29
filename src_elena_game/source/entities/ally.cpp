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
    scaleX = 1.0f;
    scaleY = 1.0f;
    rotation = 0.0f;
}

void Ally::triggerSquashStretch(float sx, float sy, float rot) {
    scaleX = sx;
    scaleY = sy;
    rotation = rot;
}

void Ally::update(float dt) {
    animTimer += dt;
    if (actionTimer > 0.0f) actionTimer -= dt;

    if (type == AllyType::TinyChick) {
        box.y = homeY + std::sin(animTimer * 3.4f) * 14.0f;
    }

    // Respiracion continua suave para todos los peluches aliados
    float breath = std::sin(animTimer * 3.0f);
    float targetScaleY = 1.0f + breath * 0.032f;
    float targetScaleX = 1.0f - breath * 0.020f;
    float targetRot = (type == AllyType::TinyChick) ? (std::sin(animTimer * 2.6f) * 4.0f) : 0.0f;

    scaleX = lerpf(scaleX, targetScaleX, dt * 10.0f);
    scaleY = lerpf(scaleY, targetScaleY, dt * 10.0f);
    rotation = lerpf(rotation, targetRot, dt * 10.0f);
}

void Ally::render(SDL_Renderer* r, AssetManager& assets, float camX, float camY, float timeSec) const {
    (void)timeSec;
    std::string sprite;
    float baseH = 92.0f;

    switch (type) {
        case AllyType::HoneyBear:
            sprite = (actionTimer > 0.0f) ? "ally_honey_launch" : "ally_honey_idle";
            baseH = 102.0f;
            break;
        case AllyType::Elephant:
            sprite = "ally_elephant";
            baseH = 88.0f;
            break;
        case AllyType::TinyChick:
            sprite = activated ? "ally_chick_idle" : "ally_chick_carry";
            baseH = 56.0f;
            break;
    }

    TextureEntry tex = assets.getTexture(sprite);
    if (!tex.tex) return;

    float baseW = (tex.h > 0) ? (static_cast<float>(tex.w) * baseH / static_cast<float>(tex.h)) : baseH;
    float drawW = baseW * scaleX;
    float drawH = baseH * scaleY;

    float footX = box.centerX() - camX;
    float footY = box.bottom() - camY + 4.0f;

    SDL_FRect dst{
        footX - drawW * 0.5f,
        footY - drawH,
        drawW,
        drawH
    };
    SDL_FPoint pivot{ drawW * 0.5f, drawH };
    SDL_RenderCopyExF(r, tex.tex, nullptr, &dst, static_cast<double>(rotation), &pivot, SDL_FLIP_NONE);

    // Friendly indicator badge above ally
    int labelY = static_cast<int>(dst.y) - 26;
    if (type == AllyType::HoneyBear) {
        assets.drawText("^ IMPULSO ^",
                        static_cast<int>(footX),
                        labelY, 18, SDL_Color{255, 240, 120, 255}, true, true);
    } else if (type == AllyType::Elephant) {
        SDL_Color c = activated ? SDL_Color{120, 240, 255, 255} : SDL_Color{255, 255, 255, 230};
        assets.drawText(activated ? "CHECKPOINT OK!" : "CHECKPOINT",
                        static_cast<int>(footX),
                        labelY, 18, c, true, true);
    } else if (type == AllyType::TinyChick && !activated) {
        assets.drawText("REGALO!",
                        static_cast<int>(footX),
                        static_cast<int>(dst.y) - 22, 17, SDL_Color{255, 230, 130, 255}, true, true);
    }
}
