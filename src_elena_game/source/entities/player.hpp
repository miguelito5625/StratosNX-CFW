#pragma once

#include "core/assets.hpp"
#include "core/input.hpp"
#include "core/types.hpp"
#include "game/particles.hpp"
#include "level/level.hpp"
#include <SDL.h>

enum class PlayerAnim {
    Idle,
    Run,
    Jump,
    Fall,
    Crouch,
    Attack,
    Hurt,
    Victory
};

class Player {
public:
    void reset(float x, float y, int hearts = 4);
    void update(float dt, const InputState& in, const Level& level,
                AssetManager& assets, InputManager& inputMgr, ParticleSystem& particles);
    void render(SDL_Renderer* r, AssetManager& assets, float camX, float camY) const;

    bool takeDamage(float knockDirX, AssetManager& assets, InputManager& inputMgr, ParticleSystem& particles);
    void heal(int amount);
    void applyBounce(float vy);
    void setVictory();

    RectF hitbox() const { return m_box; }
    RectF attackBox() const;
    bool isAttacking() const { return m_attackTimer > 0.0f; }
    bool isInvulnerable() const { return m_invulnTimer > 0.0f; }
    bool isDead() const { return m_hearts <= 0; }
    bool isVictory() const { return m_victory; }
    bool isOnGround() const { return m_onGround; }
    bool isFacingRight() const { return m_facingRight; }

    Vec2 velocity() const { return m_vel; }
    int hearts() const { return m_hearts; }
    int maxHearts() const { return 4; }

private:
    RectF m_box{144.0f, 480.0f, 44.0f, 74.0f};
    Vec2 m_vel{0.0f, 0.0f};

    bool m_facingRight = true;
    bool m_onGround = false;
    bool m_crouching = false;
    bool m_victory = false;
    bool m_jumpCutApplied = false;

    int m_hearts = 4;

    float m_coyoteTimer = 0.0f;
    float m_jumpBufferTimer = 0.0f;
    float m_dropThroughTimer = 0.0f;
    float m_skidDustTimer = 0.0f;

    float m_attackTimer = 0.0f;
    float m_attackCooldown = 0.0f;
    float m_hurtTimer = 0.0f;
    float m_invulnTimer = 0.0f;
    float m_animTimer = 0.0f;

    // Propiedades de animacion procedimental (Squash & Stretch)
    float m_scaleX = 1.0f;
    float m_scaleY = 1.0f;
    float m_rotation = 0.0f;
    float m_runBounceY = 0.0f;

    PlayerAnim m_anim = PlayerAnim::Idle;
};
