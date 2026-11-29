#include "entities/enemy.hpp"

#include <algorithm>
#include <cmath>

void Enemy::init(const EnemySpawn& sp, int ts) {
    if (sp.type == "spiky_bunny") type = EnemyType::SpikyBunny;
    else if (sp.type == "shadow_kitty") type = EnemyType::ShadowKitty;
    else if (sp.type == "flying_bat") type = EnemyType::FlyingBat;
    else type = EnemyType::ChompyBear;

    float w = 52.0f, h = 64.0f;
    if (type == EnemyType::SpikyBunny) { w = 48.0f; h = 54.0f; }
    else if (type == EnemyType::ShadowKitty) { w = 50.0f; h = 52.0f; }
    else if (type == EnemyType::FlyingBat) { w = 56.0f; h = 42.0f; }

    box = RectF{static_cast<float>(sp.tx * ts), static_cast<float>(sp.ty * ts), w, h};
    homeY = box.y;
    patrolMinX = static_cast<float>(sp.patrolMin * ts);
    patrolMaxX = static_cast<float>(sp.patrolMax * ts);
    vel = Vec2{-85.0f, 0.0f};
    alive = true;
    facingRight = false;
    onGround = false;
    actionActive = false;
    aiTimer = 0.8f;
    actionTimer = 0.0f;
    defeatTimer = 0.0f;
    hitFlashTimer = 0.0f;
    scaleX = 1.0f;
    scaleY = 1.0f;
    rotation = 0.0f;
}

void Enemy::defeat(float knockDirX) {
    if (!alive) return;
    alive = false;
    defeatTimer = 0.45f;
    hitFlashTimer = 0.14f;
    vel = Vec2{knockDirX * 145.0f, -185.0f};
    scaleX = 1.28f;
    scaleY = 0.72f;
}

void Enemy::update(float dt, const RectF& playerBox, const Level& level) {
    if (hitFlashTimer > 0.0f) {
        hitFlashTimer = std::max(0.0f, hitFlashTimer - dt);
    }

    if (!alive) {
        if (defeatTimer > 0.0f) {
            defeatTimer -= dt;
            box.x += vel.x * dt;
            box.y += vel.y * dt;
            vel.y += 650.0f * dt;
            scaleX = lerpf(scaleX, 0.85f, dt * 8.0f);
            scaleY = lerpf(scaleY, 0.85f, dt * 8.0f);
            rotation += 340.0f * dt;
        }
        return;
    }

    bool wasOnGround = onGround;
    float prevVy = vel.y;

    aiTimer += dt;
    float dx = playerBox.centerX() - box.centerX();
    float dy = playerBox.centerY() - box.centerY();
    float distX = std::fabs(dx);
    float distY = std::fabs(dy);

    switch (type) {
        case EnemyType::ChompyBear: {
            if (actionTimer > 0.0f) {
                actionTimer -= dt;
                actionActive = true;
            } else {
                actionActive = false;
                if (distX < 190.0f && distY < 75.0f) {
                    facingRight = (dx > 0.0f);
                    vel.x = facingRight ? 210.0f : -210.0f;
                    actionTimer = 0.55f;
                    actionActive = true;
                    scaleX = 1.15f;
                    scaleY = 0.88f;
                } else {
                    float spd = 85.0f;
                    if (box.x <= patrolMinX) facingRight = true;
                    if (box.x >= patrolMaxX) facingRight = false;
                    vel.x = facingRight ? spd : -spd;
                }
            }
            vel.y += 1350.0f * dt;
            level.moveAndCollide(box, vel, dt, onGround, false);
            break;
        }

        case EnemyType::SpikyBunny: {
            if (actionTimer > 0.0f) {
                actionTimer -= dt;
                actionActive = true;
                vel.x = facingRight ? 260.0f : -260.0f;
                if (box.x <= patrolMinX) { facingRight = true; actionTimer = 0.0f; }
                if (box.x >= patrolMaxX) { facingRight = false; actionTimer = 0.0f; }
            } else {
                actionActive = false;
                if (distX < 250.0f && distY < 80.0f && onGround) {
                    facingRight = (dx > 0.0f);
                    actionTimer = 0.85f;
                    actionActive = true;
                    scaleX = 1.18f;
                    scaleY = 0.84f;
                } else {
                    if (box.x <= patrolMinX) facingRight = true;
                    if (box.x >= patrolMaxX) facingRight = false;
                    vel.x = facingRight ? 95.0f : -95.0f;
                    if (onGround && std::fmod(aiTimer, 1.3f) < 0.05f) {
                        vel.y = -390.0f;
                        scaleX = 0.85f;
                        scaleY = 1.18f;
                    }
                }
            }
            vel.y += 1350.0f * dt;
            level.moveAndCollide(box, vel, dt, onGround, false);
            break;
        }

        case EnemyType::ShadowKitty: {
            if (actionTimer > 0.0f) {
                actionTimer -= dt;
                actionActive = !onGround;
            } else {
                actionActive = false;
                vel.x *= 0.85f;
                if (distX < 250.0f && distY < 130.0f && onGround) {
                    facingRight = (dx > 0.0f);
                    vel.x = facingRight ? 255.0f : -255.0f;
                    vel.y = -460.0f;
                    actionTimer = 1.25f;
                    actionActive = true;
                    scaleX = 0.84f;
                    scaleY = 1.20f;
                } else {
                    facingRight = (dx > 0.0f);
                }
            }
            vel.y += 1350.0f * dt;
            level.moveAndCollide(box, vel, dt, onGround, false);
            break;
        }

        case EnemyType::FlyingBat: {
            if (actionActive) {
                // Swoop dive then return up
                actionTimer += dt;
                box.x += vel.x * dt;
                box.y += vel.y * dt;
                vel.y -= 520.0f * dt;
                if (actionTimer > 1.15f || box.y <= homeY) {
                    actionActive = false;
                    box.y = homeY;
                    actionTimer = 0.0f;
                }
            } else {
                if (box.x <= patrolMinX) facingRight = true;
                if (box.x >= patrolMaxX) facingRight = false;
                vel.x = facingRight ? 115.0f : -115.0f;
                box.x += vel.x * dt;
                box.y = homeY + std::sin(aiTimer * 4.2f) * 26.0f;

                if (distX < 120.0f && dy > 20.0f && dy < 280.0f && aiTimer > 1.5f) {
                    actionActive = true;
                    actionTimer = 0.0f;
                    facingRight = (dx > 0.0f);
                    vel.x = facingRight ? 140.0f : -140.0f;
                    vel.y = 320.0f;
                    aiTimer = 0.0f;
                    scaleX = 0.88f;
                    scaleY = 1.15f;
                }
            }
            break;
        }
    }

    // Aterrizaje suave para peluches terrestres
    if (type != EnemyType::FlyingBat && !wasOnGround && onGround && prevVy > 110.0f) {
        scaleX = 1.20f;
        scaleY = 0.80f;
    }

    // Respiracion y balanceo procedimental de peluche
    float breath = std::sin(aiTimer * 3.8f);
    float targetScaleY = 1.0f + breath * 0.035f;
    float targetScaleX = 1.0f - breath * 0.025f;
    float targetRot = std::clamp(vel.x / 200.0f, -1.0f, 1.0f) * 4.0f;

    if (type == EnemyType::SpikyBunny && actionActive) {
        targetRot = facingRight ? 10.0f : -10.0f;
    } else if (type == EnemyType::FlyingBat) {
        targetRot = std::clamp(vel.x / 140.0f, -1.0f, 1.0f) * 7.0f;
    }

    scaleX = lerpf(scaleX, targetScaleX, dt * 11.0f);
    scaleY = lerpf(scaleY, targetScaleY, dt * 11.0f);
    rotation = lerpf(rotation, targetRot, dt * 11.0f);
}

void Enemy::render(SDL_Renderer* r, AssetManager& assets, float camX, float camY, float timeSec) const {
    if (!alive && defeatTimer <= 0.0f) return;

    std::string sprite;
    float baseH = 74.0f;

    if (!alive) {
        sprite = "enemy_chompy_defeated";
        baseH = 68.0f;
    } else {
        switch (type) {
            case EnemyType::ChompyBear:
                sprite = actionActive ? "enemy_chompy_bite" : "enemy_chompy_patrol";
                baseH = 78.0f;
                break;
            case EnemyType::SpikyBunny:
                sprite = actionActive ? "enemy_bunny_roll" : "enemy_bunny_hop";
                baseH = actionActive ? 62.0f : 70.0f;
                break;
            case EnemyType::ShadowKitty:
                sprite = actionActive ? "enemy_kitty_pounce" : "enemy_kitty_idle";
                baseH = 66.0f;
                break;
            case EnemyType::FlyingBat:
                sprite = (actionActive || static_cast<int>(timeSec * 8.0f) % 2 == 0)
                             ? "enemy_bat_dive" : "enemy_bat_flap";
                baseH = 56.0f;
                break;
        }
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
    SDL_FPoint pivot{ drawW * 0.5f, alive ? drawH : (drawH * 0.5f) };
    SDL_RendererFlip flip = facingRight ? SDL_FLIP_NONE : SDL_FLIP_HORIZONTAL;

    SDL_RenderCopyExF(r, tex.tex, nullptr, &dst, static_cast<double>(rotation), &pivot, flip);

    // Destello breve brillante sobre el peluche al recibir un golpe
    if (hitFlashTimer > 0.0f) {
        Uint8 flashAlpha = static_cast<Uint8>(std::clamp(hitFlashTimer / 0.14f, 0.0f, 1.0f) * 230.0f);
        SDL_SetTextureBlendMode(tex.tex, SDL_BLENDMODE_ADD);
        SDL_SetTextureAlphaMod(tex.tex, flashAlpha);
        SDL_RenderCopyExF(r, tex.tex, nullptr, &dst, static_cast<double>(rotation), &pivot, flip);
        SDL_SetTextureAlphaMod(tex.tex, 255);
        SDL_SetTextureBlendMode(tex.tex, SDL_BLENDMODE_BLEND);
    }
}
