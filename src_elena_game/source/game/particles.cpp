#include "game/particles.hpp"

#include <cmath>
#include <cstdlib>

namespace {
float randRange(float lo, float hi) {
    return lo + (static_cast<float>(std::rand()) / static_cast<float>(RAND_MAX)) * (hi - lo);
}
}

void ParticleSystem::clear() {
    m_particles.clear();
    m_texts.clear();
}

void ParticleSystem::update(float dt) {
    for (auto it = m_particles.begin(); it != m_particles.end(); ) {
        it->life -= dt;
        if (it->life <= 0.0f) {
            it = m_particles.erase(it);
        } else {
            it->vel.y += it->gravity * dt;
            it->pos.x += it->vel.x * dt;
            it->pos.y += it->vel.y * dt;
            ++it;
        }
    }

    for (auto it = m_texts.begin(); it != m_texts.end(); ) {
        it->life -= dt;
        if (it->life <= 0.0f) {
            it = m_texts.erase(it);
        } else {
            it->pos.y -= 42.0f * dt;
            ++it;
        }
    }
}

void ParticleSystem::render(SDL_Renderer* r, AssetManager& assets, float camX, float camY) const {
    SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_BLEND);
    for (const auto& p : m_particles) {
        float a = std::max(0.0f, p.life / p.maxLife);
        SDL_SetRenderDrawColor(r, p.color.r, p.color.g, p.color.b, static_cast<Uint8>(p.color.a * a));
        int sz = static_cast<int>(p.size * (0.45f + 0.55f * a));
        SDL_Rect rc{
            static_cast<int>(p.pos.x - camX - sz * 0.5f),
            static_cast<int>(p.pos.y - camY - sz * 0.5f),
            sz, sz
        };
        SDL_RenderFillRect(r, &rc);
    }

    for (const auto& t : m_texts) {
        assets.drawText(t.text,
                        static_cast<int>(t.pos.x - camX),
                        static_cast<int>(t.pos.y - camY),
                        22, t.color, true, true);
    }
}

void ParticleSystem::spawnFluffBurst(float x, float y, int count) {
    for (int i = 0; i < count; ++i) {
        Particle p;
        p.pos = {x, y};
        float ang = randRange(0.0f, 6.283f);
        float spd = randRange(60.0f, 210.0f);
        p.vel = {std::cos(ang) * spd, std::sin(ang) * spd - 70.0f};
        p.maxLife = randRange(0.35f, 0.70f);
        p.life = p.maxLife;
        p.size = randRange(7.0f, 14.0f);
        p.color = {255, 250, 245, 240};
        p.gravity = 220.0f;
        m_particles.push_back(p);
    }
}

void ParticleSystem::spawnSparkles(float x, float y, int count, SDL_Color c) {
    for (int i = 0; i < count; ++i) {
        Particle p;
        p.pos = {x, y};
        float ang = randRange(0.0f, 6.283f);
        float spd = randRange(55.0f, 180.0f);
        p.vel = {std::cos(ang) * spd, std::sin(ang) * spd};
        p.maxLife = randRange(0.22f, 0.45f);
        p.life = p.maxLife;
        p.size = randRange(5.0f, 10.0f);
        p.color = c;
        p.gravity = 80.0f;
        m_particles.push_back(p);
    }
}

void ParticleSystem::spawnWaterSplash(float x, float y, int count) {
    for (int i = 0; i < count; ++i) {
        Particle p;
        p.pos = {x, y};
        p.vel = {randRange(-110.0f, 140.0f), randRange(-290.0f, -150.0f)};
        p.maxLife = randRange(0.45f, 0.85f);
        p.life = p.maxLife;
        p.size = randRange(6.0f, 12.0f);
        p.color = (i % 2 == 0) ? SDL_Color{105, 205, 255, 240} : SDL_Color{200, 242, 255, 240};
        p.gravity = 580.0f;
        m_particles.push_back(p);
    }
}

void ParticleSystem::spawnText(float x, float y, const std::string& text, SDL_Color color) {
    FloatingText ft;
    ft.pos = {x, y};
    ft.text = text;
    ft.maxLife = 1.05f;
    ft.life = ft.maxLife;
    ft.color = color;
    m_texts.push_back(ft);
}
