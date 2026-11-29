#include "entities/player.hpp"

#include <algorithm>
#include <cmath>

namespace {
constexpr float GRAVITY         = 1480.0f;
constexpr float MAX_FALL_SPEED  = 860.0f;
constexpr float MOVE_SPEED      = 310.0f;
constexpr float GROUND_ACCEL    = 2400.0f;
constexpr float AIR_ACCEL       = 1550.0f;
constexpr float JUMP_VEL        = -615.0f;
constexpr float STAND_H         = 74.0f;
constexpr float CROUCH_H        = 52.0f;
}

void Player::reset(float x, float y, int hearts) {
    m_box = RectF{x, y, 44.0f, STAND_H};
    m_vel = Vec2{0.0f, 0.0f};
    m_facingRight = true;
    m_onGround = false;
    m_crouching = false;
    m_victory = false;
    m_hearts = std::clamp(hearts, 1, 4);
    m_coyoteTimer = 0.0f;
    m_jumpBufferTimer = 0.0f;
    m_dropThroughTimer = 0.0f;
    m_attackTimer = 0.0f;
    m_attackCooldown = 0.0f;
    m_hurtTimer = 0.0f;
    m_invulnTimer = 0.0f;
    m_animTimer = 0.0f;
    m_anim = PlayerAnim::Idle;
}

void Player::heal(int amount) {
    m_hearts = std::min(maxHearts(), m_hearts + amount);
}

void Player::applyBounce(float vy) {
    m_vel.y = vy;
    m_onGround = false;
    m_coyoteTimer = 0.0f;
    m_crouching = false;
}

void Player::setVictory() {
    m_victory = true;
    m_vel.x = 0.0f;
    m_anim = PlayerAnim::Victory;
}

bool Player::takeDamage(float knockDirX, AssetManager& assets, InputManager& inputMgr, ParticleSystem& particles) {
    if (m_invulnTimer > 0.0f || m_victory || m_hearts <= 0) return false;

    m_hearts = std::max(0, m_hearts - 1);
    m_hurtTimer = 0.34f;
    m_invulnTimer = 1.45f;
    m_attackTimer = 0.0f;
    m_vel.x = knockDirX * 260.0f;
    m_vel.y = -340.0f;
    m_onGround = false;

    assets.playSfx("sfx_hurt");
    inputMgr.rumble(0.75f, 0.22f);
    particles.spawnSparkles(m_box.centerX(), m_box.centerY(), 12, SDL_Color{255, 110, 145, 255});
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

    if (m_victory) {
        m_vel.y = std::min(MAX_FALL_SPEED, m_vel.y + GRAVITY * dt);
        level.moveAndCollide(m_box, m_vel, dt, m_onGround, false);
        m_anim = PlayerAnim::Victory;
        return;
    }

    // Crouch handling
    bool wantCrouch = m_onGround && in.downHeld && m_hurtTimer <= 0.0f;
    if (wantCrouch && !m_crouching) {
        m_box.y += (STAND_H - CROUCH_H);
        m_box.h = CROUCH_H;
        m_crouching = true;
    } else if (!wantCrouch && m_crouching) {
        m_box.y -= (STAND_H - CROUCH_H);
        m_box.h = STAND_H;
        m_crouching = false;
    }

    // Horizontal movement
    if (m_hurtTimer <= 0.0f) {
        float targetVx = m_crouching ? 0.0f : (in.moveX * MOVE_SPEED);
        float accel = m_onGround ? GROUND_ACCEL : AIR_ACCEL;
        if (m_vel.x < targetVx) {
            m_vel.x = std::min(targetVx, m_vel.x + accel * dt);
        } else if (m_vel.x > targetVx) {
            m_vel.x = std::max(targetVx, m_vel.x - accel * dt);
        }

        if (in.moveX > 0.1f) m_facingRight = true;
        else if (in.moveX < -0.1f) m_facingRight = false;
    }

    // Coyote time & jump buffer
    if (m_onGround) m_coyoteTimer = 0.11f;
    else m_coyoteTimer = std::max(0.0f, m_coyoteTimer - dt);

    if (in.jumpPressed) {
        if (m_crouching) {
            // Drop through wooden bridge
            m_dropThroughTimer = 0.22f;
            m_onGround = false;
            m_coyoteTimer = 0.0f;
        } else {
            m_jumpBufferTimer = 0.12f;
        }
    } else {
        m_jumpBufferTimer = std::max(0.0f, m_jumpBufferTimer - dt);
    }

    if (m_jumpBufferTimer > 0.0f && m_coyoteTimer > 0.0f && m_hurtTimer <= 0.0f) {
        m_vel.y = JUMP_VEL;
        m_onGround = false;
        m_coyoteTimer = 0.0f;
        m_jumpBufferTimer = 0.0f;
        assets.playSfx("sfx_jump");
        particles.spawnFluffBurst(m_box.centerX(), m_box.bottom(), 5);
    }

    // Variable jump height
    if (!in.jumpHeld && m_vel.y < -220.0f) {
        m_vel.y *= 0.86f;
    }

    // Star Rattle attack
    if (in.attackPressed && m_attackCooldown <= 0.0f && m_hurtTimer <= 0.0f) {
        m_attackTimer = 0.26f;
        m_attackCooldown = 0.34f;
        assets.playSfx("sfx_attack");
        inputMgr.rumble(0.25f, 0.07f);
        RectF ab = attackBox();
        particles.spawnSparkles(ab.centerX(), ab.centerY(), 8, SDL_Color{255, 232, 95, 255});
    }

    // Gravity + tile collision
    m_vel.y = std::min(MAX_FALL_SPEED, m_vel.y + GRAVITY * dt);
    level.moveAndCollide(m_box, m_vel, dt, m_onGround, m_dropThroughTimer > 0.0f);

    // Choose animation state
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
}

void Player::render(SDL_Renderer* r, AssetManager& assets, float camX, float camY) const {
    // Blink when invulnerable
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

    int drawH = (m_anim == PlayerAnim::Crouch) ? 72 : 94;
    int drawW = (tex.h > 0) ? (tex.w * drawH / tex.h) : 76;

    int dx = static_cast<int>(m_box.centerX() - camX - drawW * 0.5f);
    int dy = static_cast<int>(m_box.bottom() - camY - drawH + 4);

    SDL_Rect dst{dx, dy, drawW, drawH};
    SDL_RendererFlip flip = m_facingRight ? SDL_FLIP_NONE : SDL_FLIP_HORIZONTAL;
    SDL_RenderCopyEx(r, tex.tex, nullptr, &dst, 0.0, nullptr, flip);

    // Subtle golden rattle swing arc while attacking
    if (m_attackTimer > 0.0f) {
        RectF ab = attackBox();
        TextureEntry rattle = assets.getTexture("item_rattle");
        if (rattle.tex) {
            SDL_Rect rdst{
                static_cast<int>(ab.centerX() - camX - 20),
                static_cast<int>(ab.centerY() - camY - 20),
                40, 40
            };
            double angle = m_facingRight ? (m_attackTimer * 280.0 - 40.0) : (-m_attackTimer * 280.0 + 40.0);
            SDL_RenderCopyEx(r, rattle.tex, nullptr, &rdst, angle, nullptr, flip);
        }
    }
}
