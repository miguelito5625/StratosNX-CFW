#include "entities/enemy.hpp"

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
    actionActive = false;
    aiTimer = 0.8f;
    actionTimer = 0.0f;
    defeatTimer = 0.0f;
}

void Enemy::defeat() {
    if (!alive) return;
    alive = false;
    defeatTimer = 0.45f;
    vel = Vec2{0.0f, -140.0f};
}

void Enemy::update(float dt, const RectF& playerBox, const Level& level) {
    if (!alive) {
        if (defeatTimer > 0.0f) {
            defeatTimer -= dt;
            box.y += vel.y * dt;
            vel.y += 650.0f * dt;
        }
        return;
    }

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
                } else {
                    if (box.x <= patrolMinX) facingRight = true;
                    if (box.x >= patrolMaxX) facingRight = false;
                    vel.x = facingRight ? 95.0f : -95.0f;
                    if (onGround && std::fmod(aiTimer, 1.3f) < 0.05f) {
                        vel.y = -390.0f;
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
                vel.y -= 520.0f * dt; // curve back upward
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
                }
            }
            break;
        }
    }
}

void Enemy::render(SDL_Renderer* r, AssetManager& assets, float camX, float camY, float timeSec) const {
    if (!alive && defeatTimer <= 0.0f) return;

    std::string sprite;
    int drawH = 74;

    if (!alive) {
        sprite = "enemy_chompy_defeated";
        drawH = 68;
    } else {
        switch (type) {
            case EnemyType::ChompyBear:
                sprite = actionActive ? "enemy_chompy_bite" : "enemy_chompy_patrol";
                drawH = 78;
                break;
            case EnemyType::SpikyBunny:
                sprite = actionActive ? "enemy_bunny_roll" : "enemy_bunny_hop";
                drawH = actionActive ? 62 : 70;
                break;
            case EnemyType::ShadowKitty:
                sprite = actionActive ? "enemy_kitty_pounce" : "enemy_kitty_idle";
                drawH = 66;
                break;
            case EnemyType::FlyingBat:
                sprite = (actionActive || static_cast<int>(timeSec * 8.0f) % 2 == 0)
                             ? "enemy_bat_dive" : "enemy_bat_flap";
                drawH = 56;
                break;
        }
    }

    TextureEntry tex = assets.getTexture(sprite);
    if (!tex.tex) return;

    int drawW = (tex.h > 0) ? (tex.w * drawH / tex.h) : drawH;
    SDL_Rect dst{
        static_cast<int>(box.centerX() - camX - drawW * 0.5f),
        static_cast<int>(box.bottom() - camY - drawH + 4),
        drawW, drawH
    };
    SDL_RendererFlip flip = facingRight ? SDL_FLIP_NONE : SDL_FLIP_HORIZONTAL;
    double angle = (!alive) ? static_cast<double>((0.45f - defeatTimer) * 320.0f) : 0.0;
    SDL_RenderCopyEx(r, tex.tex, nullptr, &dst, angle, nullptr, flip);
}
