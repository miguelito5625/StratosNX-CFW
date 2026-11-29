#include "entities/player.hpp"

#include <algorithm>
#include <cmath>

namespace {
constexpr float GRAVITY            = 1480.0f;
constexpr float MAX_FALL_SPEED     = 860.0f;
constexpr float MOVE_SPEED         = 315.0f;
constexpr float GROUND_ACCEL       = 1950.0f;
constexpr float GROUND_TURN_ACCEL  = 3100.0f;
constexpr float GROUND_FRICTION    = 2100.0f;
constexpr float AIR_ACCEL          = 1450.0f;
constexpr float AIR_FRICTION       = 420.0f;
constexpr float JUMP_VEL           = -615.0f;
constexpr float COYOTE_TIME        = 0.10f;
constexpr float JUMP_BUFFER_TIME   = 0.10f;
constexpr float STAND_H            = 74.0f;
constexpr float CROUCH_H           = 52.0f;
}

void Player::reset(float x, float y, int hearts) {
    m_box = RectF{x, y, 44.0f, STAND_H};
    m_vel = Vec2{0.0f, 0.0f};
    m_facingRight = true;
    m_onGround = false;
    m_crouching = false;
    m_victory = false;
    m_jumpCutApplied = false;
    m_hearts = std::clamp(hearts, 1, 4);
    m_coyoteTimer = 0.0f;
    m_jumpBufferTimer = 0.0f;
    m_dropThroughTimer = 0.0f;
    m_skidDustTimer = 0.0f;
    m_attackTimer = 0.0f;
    m_attackCooldown = 0.0f;
    m_hurtTimer = 0.0f;
    m_invulnTimer = 0.0f;
    m_animTimer = 0.0f;
    m_scaleX = 1.0f;
    m_scaleY = 1.0f;
    m_rotation = 0.0f;
    m_runBounceY = 0.0f;
    m_anim = PlayerAnim::Idle;
}

void Player::heal(int amount) {
    m_hearts = std::min(maxHearts(), m_hearts + amount);
    m_scaleX = 0.90f;
    m_scaleY = 1.14f;
}

void Player::applyBounce(float vy) {
    m_vel.y = vy;
    m_onGround = false;
    m_coyoteTimer = 0.0f;
    m_crouching = false;
    m_jumpCutApplied = false;
    m_scaleX = 0.82f;
    m_scaleY = 1.22f;
}

void Player::setVictory() {
    m_victory = true;
    m_vel.x = 0.0f;
    m_anim = PlayerAnim::Victory;
    m_scaleX = 0.88f;
    m_scaleY = 1.16f;
    m_rotation = 0.0f;
}

bool Player::takeDamage(float knockDirX, AssetManager& assets, InputManager& inputMgr, ParticleSystem& particles) {
    if (m_invulnTimer > 0.0f || m_victory || m_hearts <= 0) return false;

    m_hearts = std::max(0, m_hearts - 1);
    m_hurtTimer = 0.34f;
    m_invulnTimer = 1.45f;
    m_attackTimer = 0.0f;
    m_jumpCutApplied = true;
    m_vel.x = knockDirX * 265.0f;
    m_vel.y = -345.0f;
    m_onGround = false;

    // Impulso de escala e inclinacion al recibir dano
    m_scaleX = 1.24f;
    m_scaleY = 0.76f;
    m_rotation = knockDirX * 14.0f;

    assets.playSfx("sfx_hurt");
    inputMgr.rumble(0.75f, 0.22f);
    particles.spawnSparkles(m_box.centerX(), m_box.centerY(), 14, SDL_Color{255, 110, 145, 255});
    return true;
}

RectF Player::attackBox() const {
    if (m_attackTimer <= 0.0f) return RectF{0, 0, 0, 0};
    float w = 64.0f;
    float h = 58.0f;
    float ax = m_facingRight ? (m_box.right() - 6.0f) : (m_box.left() - w + 6.0f);
    float ay = m_box.y + 8.0f;
    return RectF{ax, ay, w, h};
}

void Player::update(float dt, const InputState& in, const Level& level,
                    AssetManager& assets, InputManager& inputMgr, ParticleSystem& particles) {
    m_animTimer += dt;
    if (m_invulnTimer > 0.0f) m_invulnTimer -= dt;
    if (m_attackTimer > 0.0f) m_attackTimer -= dt;
    if (m_attackCooldown > 0.0f) m_attackCooldown -= dt;
    if (m_hurtTimer > 0.0f) m_hurtTimer -= dt;
    if (m_dropThroughTimer > 0.0f) m_dropThroughTimer -= dt;
    if (m_skidDustTimer > 0.0f) m_skidDustTimer -= dt;

    bool wasOnGround = m_onGround;
    float prevVy = m_vel.y;

    if (m_victory) {
        m_vel.y = std::min(MAX_FALL_SPEED, m_vel.y + GRAVITY * dt);
        level.moveAndCollide(m_box, m_vel, dt, m_onGround, false);
        m_anim = PlayerAnim::Victory;
        m_scaleX = lerpf(m_scaleX, 1.0f, dt * 10.0f);
        m_scaleY = lerpf(m_scaleY, 1.0f + std::sin(m_animTimer * 5.0f) * 0.04f, dt * 10.0f);
        m_rotation = lerpf(m_rotation, 0.0f, dt * 10.0f);
        m_runBounceY = 0.0f;
        return;
    }

    // Agacharse
    bool wantCrouch = m_onGround && in.downHeld && m_hurtTimer <= 0.0f;
    if (wantCrouch && !m_crouching) {
        m_box.y += (STAND_H - CROUCH_H);
        m_box.h = CROUCH_H;
        m_crouching = true;
        m_scaleX = 1.15f;
        m_scaleY = 0.85f;
    } else if (!wantCrouch && m_crouching) {
        m_box.y -= (STAND_H - CROUCH_H);
        m_box.h = STAND_H;
        m_crouching = false;
        m_scaleX = 0.92f;
        m_scaleY = 1.08f;
    }

    // Movimiento horizontal con aceleracion, giro rapido y friccion suave
    if (m_hurtTimer <= 0.0f) {
        float targetVx = m_crouching ? 0.0f : (in.moveX * MOVE_SPEED);
        bool hasInput = !m_crouching && (std::fabs(in.moveX) > 0.08f);
        bool turning = hasInput && ((in.moveX * m_vel.x) < -15.0f);

        float rate = 0.0f;
        if (m_onGround) {
            if (turning) rate = GROUND_TURN_ACCEL;
            else if (hasInput) rate = GROUND_ACCEL;
            else rate = GROUND_FRICTION;
        } else {
            rate = hasInput ? AIR_ACCEL : AIR_FRICTION;
        }

        if (m_vel.x < targetVx) {
            m_vel.x = std::min(targetVx, m_vel.x + rate * dt);
        } else if (m_vel.x > targetVx) {
            m_vel.x = std::max(targetVx, m_vel.x - rate * dt);
        }

        // Polvo al cambiar de direccion rapido en el suelo
        if (m_onGround && turning && std::fabs(m_vel.x) > 130.0f && m_skidDustTimer <= 0.0f) {
            float dustDir = (m_vel.x > 0.0f) ? 1.0f : -1.0f;
            particles.spawnDust(m_box.centerX(), m_box.bottom(), 5, dustDir);
            m_scaleX = 1.10f;
            m_scaleY = 0.92f;
            m_skidDustTimer = 0.14f;
        }

        if (in.moveX > 0.1f) m_facingRight = true;
        else if (in.moveX < -0.1f) m_facingRight = false;
    } else {
        // Desaceleracion suave del knockback en el suelo
        float drag = m_onGround ? (GROUND_FRICTION * 0.65f) : (AIR_FRICTION * 0.5f);
        if (m_vel.x > 0.0f) m_vel.x = std::max(0.0f, m_vel.x - drag * dt);
        else if (m_vel.x < 0.0f) m_vel.x = std::min(0.0f, m_vel.x + drag * dt);
    }

    // Coyote Time (0.10 s) y Jump Buffering (0.10 s)
    if (m_onGround) m_coyoteTimer = COYOTE_TIME;
    else m_coyoteTimer = std::max(0.0f, m_coyoteTimer - dt);

    if (in.jumpPressed) {
        if (m_crouching) {
            // Bajar a traves de puente de madera
            m_dropThroughTimer = 0.22f;
            m_onGround = false;
            m_coyoteTimer = 0.0f;
        } else {
            m_jumpBufferTimer = JUMP_BUFFER_TIME;
        }
    } else {
        m_jumpBufferTimer = std::max(0.0f, m_jumpBufferTimer - dt);
    }

    // Ejecutar salto (normal, coyote o buffered)
    if (m_jumpBufferTimer > 0.0f && m_coyoteTimer > 0.0f && m_hurtTimer <= 0.0f) {
        m_vel.y = JUMP_VEL;
        m_onGround = false;
        m_coyoteTimer = 0.0f;
        m_jumpBufferTimer = 0.0f;
        m_jumpCutApplied = false;

        // Estiramiento vertical al saltar
        m_scaleX = 0.85f;
        m_scaleY = 1.18f;

        assets.playSfx("sfx_jump");
        particles.spawnDust(m_box.centerX(), m_box.bottom(), 7, 0.0f);
    }

    // Salto variable: al soltar A/B mientras sube, reduce vy a la mitad
    if (!in.jumpHeld && m_vel.y < 0.0f && !m_jumpCutApplied && m_hurtTimer <= 0.0f) {
        m_vel.y *= 0.5f;
        m_jumpCutApplied = true;
    }

    // Ataque con Sonaja Magica
    if (in.attackPressed && m_attackCooldown <= 0.0f && m_hurtTimer <= 0.0f) {
        m_attackTimer = 0.26f;
        m_attackCooldown = 0.34f;

        // Pequeno impulso de escala e inclinacion al atacar
        m_scaleX = 1.16f;
        m_scaleY = 0.90f;
        m_rotation = m_facingRight ? 6.0f : -6.0f;

        assets.playSfx("sfx_attack");
        inputMgr.rumble(0.25f, 0.07f);
        RectF ab = attackBox();
        particles.spawnSparkles(ab.centerX(), ab.centerY(), 10, SDL_Color{255, 232, 95, 255});
    }

    // Gravedad + colision con tiles
    m_vel.y = std::min(MAX_FALL_SPEED, m_vel.y + GRAVITY * dt);
    level.moveAndCollide(m_box, m_vel, dt, m_onGround, m_dropThroughTimer > 0.0f);

    // Detectar aterrizaje para Squash & Stretch + polvo
    if (!wasOnGround && m_onGround) {
        m_jumpCutApplied = false;
        if (prevVy > 110.0f) {
            m_scaleX = 1.22f;
            m_scaleY = 0.78f;
            particles.spawnDust(m_box.centerX(), m_box.bottom(), 8, 0.0f);
        }
    }

    // Seleccionar estado de animacion
    if (m_hurtTimer > 0.0f) {
        m_anim = PlayerAnim::Hurt;
    } else if (m_attackTimer > 0.0f) {
        m_anim = PlayerAnim::Attack;
    } else if (!m_onGround) {
        m_anim = (m_vel.y < 0.0f) ? PlayerAnim::Jump : PlayerAnim::Fall;
    } else if (m_crouching) {
        m_anim = PlayerAnim::Crouch;
    } else if (std::fabs(m_vel.x) > 25.0f) {
        m_anim = PlayerAnim::Run;
    } else {
        m_anim = PlayerAnim::Idle;
    }

    // Interpolacion procedimental (Squash & Stretch, inclinacion al correr y respiracion en Idle)
    float targetScaleX = 1.0f;
    float targetScaleY = 1.0f;
    float targetRot = 0.0f;
    float targetBounceY = 0.0f;

    if (m_anim == PlayerAnim::Idle) {
        float breath = std::sin(m_animTimer * 3.2f);
        targetScaleY = 1.0f + breath * 0.035f;
        targetScaleX = 1.0f - breath * 0.020f;
    } else if (m_anim == PlayerAnim::Run) {
        float speedRatio = std::clamp(m_vel.x / MOVE_SPEED, -1.0f, 1.0f);
        targetRot = speedRatio * 4.2f; // Inclinacion leve de ~3 a 5 grados
        float stepWave = std::fabs(std::sin(m_animTimer * 12.5f));
        targetBounceY = -stepWave * 3.5f;
        targetScaleY = 1.0f + stepWave * 0.03f;
        targetScaleX = 1.0f - stepWave * 0.02f;
    } else if (m_anim == PlayerAnim::Jump || m_anim == PlayerAnim::Fall) {
        float airTilt = std::clamp(m_vel.x / MOVE_SPEED, -1.0f, 1.0f) * 3.5f;
        targetRot = airTilt;
    }

    m_scaleX = lerpf(m_scaleX, targetScaleX, dt * 13.0f);
    m_scaleY = lerpf(m_scaleY, targetScaleY, dt * 13.0f);
    m_rotation = lerpf(m_rotation, targetRot, dt * 14.0f);
    m_runBounceY = lerpf(m_runBounceY, targetBounceY, dt * 18.0f);
}

void Player::render(SDL_Renderer* r, AssetManager& assets, float camX, float camY) const {
    // Parpadeo durante invulnerabilidad
    if (m_invulnTimer > 0.0f && static_cast<int>(m_invulnTimer * 16.0f) % 2 == 0) {
        return;
    }

    std::string spriteName = "elena_idle";
    switch (m_anim) {
        case PlayerAnim::Idle:    spriteName = "elena_idle"; break;
        case PlayerAnim::Run:     spriteName = (static_cast<int>(m_animTimer * 8.5f) % 2 == 0) ? "elena_run1" : "elena_run2"; break;
        case PlayerAnim::Jump:    spriteName = "elena_jump"; break;
        case PlayerAnim::Fall:    spriteName = "elena_fall"; break;
        case PlayerAnim::Crouch:  spriteName = "elena_crouch"; break;
        case PlayerAnim::Attack:  spriteName = "elena_attack"; break;
        case PlayerAnim::Hurt:    spriteName = "elena_hurt"; break;
        case PlayerAnim::Victory: spriteName = "elena_victory"; break;
    }

    TextureEntry tex = assets.getTexture(spriteName);
    if (!tex.tex) return;

    float baseH = (m_anim == PlayerAnim::Crouch) ? 72.0f : 94.0f;
    float baseW = (tex.h > 0) ? (static_cast<float>(tex.w) * baseH / static_cast<float>(tex.h)) : 76.0f;

    float drawW = baseW * m_scaleX;
    float drawH = baseH * m_scaleY;

    // Anclar siempre los pies al suelo (pivote inferior central)
    float footX = m_box.centerX() - camX;
    float footY = m_box.bottom() - camY + 4.0f + m_runBounceY;

    SDL_FRect dst{
        footX - drawW * 0.5f,
        footY - drawH,
        drawW,
        drawH
    };
    SDL_FPoint pivot{ drawW * 0.5f, drawH };
    SDL_RendererFlip flip = m_facingRight ? SDL_FLIP_NONE : SDL_FLIP_HORIZONTAL;
    SDL_RenderCopyExF(r, tex.tex, nullptr, &dst, static_cast<double>(m_rotation), &pivot, flip);

    // Arco brillante de la Sonaja Magica al atacar
    if (m_attackTimer > 0.0f) {
        RectF ab = attackBox();
        TextureEntry rattle = assets.getTexture("item_rattle");
        if (rattle.tex) {
            float progress = 1.0f - (m_attackTimer / 0.26f);
            float pulse = 1.0f + std::sin(progress * 3.14159f) * 0.18f;
            float rw = 40.0f * pulse;
            float rh = 40.0f * pulse;
            SDL_FRect rdst{
                ab.centerX() - camX - rw * 0.5f,
                ab.centerY() - camY - rh * 0.5f,
                rw, rh
            };
            SDL_FPoint rPivot{ rw * 0.5f, rh * 0.5f };
            double angle = m_facingRight ? (m_attackTimer * 320.0 - 45.0) : (-m_attackTimer * 320.0 + 45.0);
            SDL_RenderCopyExF(r, rattle.tex, nullptr, &rdst, angle, &rPivot, flip);
        }
    }
}
