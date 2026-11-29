#pragma once

#include "core/assets.hpp"
#include "core/types.hpp"
#include <SDL.h>
#include <array>
#include <string>

enum class ParticleKind : uint8_t {
    Dust,
    Sparkle,
    Cotton,
    Water
};

struct Particle {
    bool active = false;
    ParticleKind kind = ParticleKind::Dust;
    Vec2 pos;
    Vec2 vel;
    float life = 0.0f;
    float maxLife = 0.5f;
    float size = 6.0f;
    float gravity = 300.0f;
    float drag = 0.0f;
    SDL_Color color{255, 255, 255, 255};
};

struct FloatingText {
    bool active = false;
    Vec2 pos;
    std::string text;
    float life = 0.0f;
    float maxLife = 1.0f;
    SDL_Color color{255, 255, 255, 255};
};

class ParticleSystem {
public:
    static constexpr size_t MAX_PARTICLES = 256;
    static constexpr size_t MAX_TEXTS     = 24;

    void clear();
    void update(float dt);
    void render(SDL_Renderer* r, AssetManager& assets, float camX, float camY) const;

    void spawnDust(float x, float y, int count = 6, float dirX = 0.0f);
    void spawnFluffBurst(float x, float y, int count = 16);
    void spawnSparkles(float x, float y, int count = 10, SDL_Color c = {255, 232, 95, 255});
    void spawnWaterSplash(float x, float y, int count = 18);
    void spawnText(float x, float y, const std::string& text, SDL_Color color = {255, 245, 130, 255});

private:
    Particle* allocParticle();
    FloatingText* allocText();

    std::array<Particle, MAX_PARTICLES> m_particles{};
    std::array<FloatingText, MAX_TEXTS> m_texts{};
    size_t m_nextParticle = 0;
    size_t m_nextText = 0;
};
