#include "game/particles.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace {
float randRange(float lo, float hi) {
    return lo + (static_cast<float>(std::rand()) / static_cast<float>(RAND_MAX)) * (hi - lo);
}
}

void ParticleSystem::clear() {
    for (auto& p : m_particles) p.active = false;
    for (auto& t : m_texts) t.active = false;
    m_nextParticle = 0;
    m_nextText = 0;
}

Particle* ParticleSystem::allocParticle() {
    for (size_t i = 0; i < MAX_PARTICLES; ++i) {
        size_t idx = (m_nextParticle + i) % MAX_PARTICLES;
        if (!m_particles[idx].active) {
            m_nextParticle = (idx + 1) % MAX_PARTICLES;
            m_particles[idx] = Particle{};
            m_particles[idx].active = true;
            return &m_particles[idx];
        }
    }
    // Pool lleno: reciclar la ranura mas antigua sin asignar memoria
    Particle* p = &m_particles[m_nextParticle];
    m_nextParticle = (m_nextParticle + 1) % MAX_PARTICLES;
    *p = Particle{};
    p->active = true;
    return p;
}

FloatingText* ParticleSystem::allocText() {
    for (size_t i = 0; i < MAX_TEXTS; ++i) {
        size_t idx = (m_nextText + i) % MAX_TEXTS;
        if (!m_texts[idx].active) {
            m_nextText = (idx + 1) % MAX_TEXTS;
            m_texts[idx] = FloatingText{};
            m_texts[idx].active = true;
            return &m_texts[idx];
        }
    }
    FloatingText* t = &m_texts[m_nextText];
    m_nextText = (m_nextText + 1) % MAX_TEXTS;
    *t = FloatingText{};
    t->active = true;
    return t;
}

void ParticleSystem::update(float dt) {
    for (auto& p : m_particles) {
        if (!p.active) continue;
        p.life -= dt;
        if (p.life <= 0.0f) {
            p.active = false;
            continue;
        }
        p.vel.y += p.gravity * dt;
        if (p.drag > 0.0f) {
            float damp = std::max(0.0f, 1.0f - p.drag * dt);
            p.vel.x *= damp;
            p.vel.y *= damp;
        }
        p.pos.x += p.vel.x * dt;
        p.pos.y += p.vel.y * dt;
    }

    for (auto& t : m_texts) {
        if (!t.active) continue;
        t.life -= dt;
        if (t.life <= 0.0f) {
            t.active = false;
            continue;
        }
        t.pos.y -= 42.0f * dt;
    }
}

void ParticleSystem::render(SDL_Renderer* r, AssetManager& assets, float camX, float camY) const {
    SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_BLEND);

    for (const auto& p : m_particles) {
        if (!p.active) continue;

        float a = std::clamp(p.life / p.maxLife, 0.0f, 1.0f);
        float sx = p.pos.x - camX;
        float sy = p.pos.y - camY;
        float sz = p.size * (0.40f + 0.60f * a);

        Uint8 alpha = static_cast<Uint8>(p.color.a * a);
        SDL_SetRenderDrawColor(r, p.color.r, p.color.g, p.color.b, alpha);

        if (p.kind == ParticleKind::Sparkle) {
            // Estrellita en cruz (horizontal + vertical) para destellos de sonaja
            SDL_FRect hBar{ sx - sz * 0.85f, sy - sz * 0.22f, sz * 1.70f, sz * 0.44f };
            SDL_FRect vBar{ sx - sz * 0.22f, sy - sz * 0.85f, sz * 0.44f, sz * 1.70f };
            SDL_RenderFillRectF(r, &hBar);
            SDL_RenderFillRectF(r, &vBar);

            SDL_SetRenderDrawColor(r, 255, 255, 255, alpha);
            SDL_FRect core{ sx - sz * 0.25f, sy - sz * 0.25f, sz * 0.50f, sz * 0.50f };
            SDL_RenderFillRectF(r, &core);
        } else if (p.kind == ParticleKind::Cotton) {
            // Copo de algodon esponjoso (nucleo + 2 bordes suaves)
            SDL_FRect mainRc{ sx - sz * 0.55f, sy - sz * 0.45f, sz * 1.10f, sz * 0.90f };
            SDL_FRect puffTop{ sx - sz * 0.35f, sy - sz * 0.65f, sz * 0.70f, sz * 0.60f };
            SDL_RenderFillRectF(r, &mainRc);
            SDL_RenderFillRectF(r, &puffTop);
        } else {
            SDL_FRect rc{ sx - sz * 0.5f, sy - sz * 0.5f, sz, sz };
            SDL_RenderFillRectF(r, &rc);
        }
    }

    for (const auto& t : m_texts) {
        if (!t.active) continue;
        assets.drawText(t.text,
                        static_cast<int>(t.pos.x - camX),
                        static_cast<int>(t.pos.y - camY),
                        22, t.color, true, true);
    }
}

void ParticleSystem::spawnDust(float x, float y, int count, float dirX) {
    for (int i = 0; i < count; ++i) {
        Particle* p = allocParticle();
        p->kind = ParticleKind::Dust;
        p->pos = { x + randRange(-8.0f, 8.0f), y - randRange(1.0f, 5.0f) };
        float vx = (std::fabs(dirX) > 0.05f)
                       ? (dirX * randRange(45.0f, 135.0f) + randRange(-25.0f, 25.0f))
                       : randRange(-95.0f, 95.0f);
        p->vel = { vx, randRange(-65.0f, -15.0f) };
        p->maxLife = randRange(0.22f, 0.42f);
        p->life = p->maxLife;
        p->size = randRange(5.0f, 10.0f);
        p->color = (i % 2 == 0) ? SDL_Color{245, 236, 224, 200} : SDL_Color{225, 212, 198, 175};
        p->gravity = 70.0f;
        p->drag = 3.5f;
    }
}

void ParticleSystem::spawnFluffBurst(float x, float y, int count) {
    for (int i = 0; i < count; ++i) {
        Particle* p = allocParticle();
        p->kind = ParticleKind::Cotton;
        p->pos = { x + randRange(-10.0f, 10.0f), y + randRange(-10.0f, 10.0f) };
        float ang = randRange(0.0f, 6.28318f);
        float spd = randRange(75.0f, 235.0f);
        p->vel = { std::cos(ang) * spd, std::sin(ang) * spd - 85.0f };
        p->maxLife = randRange(0.45f, 0.85f);
        p->life = p->maxLife;
        p->size = randRange(9.0f, 16.0f);
        p->color = (i % 3 == 0) ? SDL_Color{255, 240, 248, 245} : SDL_Color{255, 252, 248, 245};
        p->gravity = 165.0f;
        p->drag = 2.4f;
    }
}

void ParticleSystem::spawnSparkles(float x, float y, int count, SDL_Color c) {
    for (int i = 0; i < count; ++i) {
        Particle* p = allocParticle();
        p->kind = ParticleKind::Sparkle;
        p->pos = { x + randRange(-10.0f, 10.0f), y + randRange(-10.0f, 10.0f) };
        float ang = randRange(0.0f, 6.28318f);
        float spd = randRange(65.0f, 195.0f);
        p->vel = { std::cos(ang) * spd, std::sin(ang) * spd };
        p->maxLife = randRange(0.22f, 0.44f);
        p->life = p->maxLife;
        p->size = randRange(6.0f, 11.0f);
        p->color = c;
        p->gravity = 55.0f;
        p->drag = 3.2f;
    }
}

void ParticleSystem::spawnWaterSplash(float x, float y, int count) {
    for (int i = 0; i < count; ++i) {
        Particle* p = allocParticle();
        p->kind = ParticleKind::Water;
        p->pos = { x, y };
        p->vel = { randRange(-110.0f, 140.0f), randRange(-290.0f, -150.0f) };
        p->maxLife = randRange(0.45f, 0.85f);
        p->life = p->maxLife;
        p->size = randRange(6.0f, 12.0f);
        p->color = (i % 2 == 0) ? SDL_Color{105, 205, 255, 240} : SDL_Color{200, 242, 255, 240};
        p->gravity = 580.0f;
        p->drag = 0.4f;
    }
}

void ParticleSystem::spawnText(float x, float y, const std::string& text, SDL_Color color) {
    FloatingText* ft = allocText();
    ft->pos = { x, y };
    ft->text = text;
    ft->maxLife = 1.05f;
    ft->life = ft->maxLife;
    ft->color = color;
}
