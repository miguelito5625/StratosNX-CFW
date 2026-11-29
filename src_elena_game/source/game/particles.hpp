#pragma once

#include "core/assets.hpp"
#include "core/types.hpp"
#include <SDL.h>
#include <string>
#include <vector>

struct Particle {
    Vec2 pos;
    Vec2 vel;
    float life = 0.0f;
    float maxLife = 0.5f;
    float size = 6.0f;
    SDL_Color color{255, 255, 255, 255};
    float gravity = 300.0f;
};

struct FloatingText {
    Vec2 pos;
    std::string text;
    float life = 0.0f;
    float maxLife = 1.0f;
    SDL_Color color{255, 255, 255, 255};
};

class ParticleSystem {
public:
    void clear();
    void update(float dt);
    void render(SDL_Renderer* r, AssetManager& assets, float camX, float camY) const;

    void spawnFluffBurst(float x, float y, int count = 14);
    void spawnSparkles(float x, float y, int count = 10, SDL_Color c = {255, 232, 95, 255});
    void spawnWaterSplash(float x, float y, int count = 18);
    void spawnText(float x, float y, const std::string& text, SDL_Color color = {255, 245, 130, 255});

private:
    std::vector<Particle> m_particles;
    std::vector<FloatingText> m_texts;
};
