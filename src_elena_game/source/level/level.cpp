#include "level/level.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace {

std::string readWholeFile(const std::string& path) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return {};
    std::fseek(f, 0, SEEK_END);
    long sz = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    if (sz <= 0) { std::fclose(f); return {}; }
    std::string out(static_cast<size_t>(sz), '\0');
    std::fread(out.data(), 1, static_cast<size_t>(sz), f);
    std::fclose(f);
    return out;
}

std::string extractJsonString(const std::string& src, const std::string& key, size_t startPos = 0) {
    std::string pat = "\"" + key + "\"";
    size_t pos = src.find(pat, startPos);
    if (pos == std::string::npos) return {};
    pos = src.find(':', pos + pat.size());
    if (pos == std::string::npos) return {};
    size_t q1 = src.find('"', pos + 1);
    if (q1 == std::string::npos) return {};
    size_t q2 = src.find('"', q1 + 1);
    if (q2 == std::string::npos) return {};
    return src.substr(q1 + 1, q2 - q1 - 1);
}

int extractJsonInt(const std::string& src, const std::string& key, int defVal, size_t startPos = 0) {
    std::string pat = "\"" + key + "\"";
    size_t pos = src.find(pat, startPos);
    if (pos == std::string::npos) return defVal;
    pos = src.find(':', pos + pat.size());
    if (pos == std::string::npos) return defVal;
    pos++;
    while (pos < src.size() && (src[pos] == ' ' || src[pos] == '\t' || src[pos] == '\n' || src[pos] == '\r')) pos++;
    return std::atoi(src.c_str() + pos);
}

std::string extractBlock(const std::string& src, const std::string& key, char openCh, char closeCh) {
    std::string pat = "\"" + key + "\"";
    size_t pos = src.find(pat);
    if (pos == std::string::npos) return {};
    size_t b = src.find(openCh, pos + pat.size());
    if (b == std::string::npos) return {};
    int depth = 0;
    for (size_t i = b; i < src.size(); ++i) {
        if (src[i] == openCh) depth++;
        else if (src[i] == closeCh) {
            depth--;
            if (depth == 0) return src.substr(b, i - b + 1);
        }
    }
    return {};
}

std::vector<std::string> splitObjects(const std::string& arrBlock) {
    std::vector<std::string> objs;
    size_t i = 0;
    while (i < arrBlock.size()) {
        size_t s = arrBlock.find('{', i);
        if (s == std::string::npos) break;
        int depth = 0;
        size_t e = s;
        for (; e < arrBlock.size(); ++e) {
            if (arrBlock[e] == '{') depth++;
            else if (arrBlock[e] == '}') {
                depth--;
                if (depth == 0) break;
            }
        }
        if (e < arrBlock.size()) {
            objs.push_back(arrBlock.substr(s, e - s + 1));
            i = e + 1;
        } else {
            break;
        }
    }
    return objs;
}

void drawFilledCircle(SDL_Renderer* r, int cx, int cy, int rad, SDL_Color c) {
    SDL_SetRenderDrawColor(r, c.r, c.g, c.b, c.a);
    for (int dy = -rad; dy <= rad; ++dy) {
        int dx = static_cast<int>(std::sqrt(static_cast<float>(rad * rad - dy * dy)));
        SDL_RenderDrawLine(r, cx - dx, cy + dy, cx + dx, cy + dy);
    }
}

} // namespace

bool Level::loadFromJson(const std::string& path) {
    std::string txt = readWholeFile(path);
    if (txt.empty()) return false;

    m_name = extractJsonString(txt, "name");
    if (m_name.empty()) m_name = "Nivel 1: Pradera de Peluche";
    m_tileSize = extractJsonInt(txt, "tile_size", 48);
    m_width    = extractJsonInt(txt, "width", 110);
    m_height   = extractJsonInt(txt, "height", 15);

    std::string spawnBlk = extractBlock(txt, "spawn", '{', '}');
    if (!spawnBlk.empty()) {
        int sx = extractJsonInt(spawnBlk, "x", 3);
        int sy = extractJsonInt(spawnBlk, "y", 10);
        m_spawnPos = Vec2{ static_cast<float>(sx * m_tileSize), static_cast<float>(sy * m_tileSize) };
    }

    std::string goalBlk = extractBlock(txt, "goal", '{', '}');
    if (!goalBlk.empty()) {
        int gx = extractJsonInt(goalBlk, "x", m_width - 6);
        int gy = extractJsonInt(goalBlk, "y", 9);
        m_goalRect = RectF{
            static_cast<float>(gx * m_tileSize),
            static_cast<float>((gy + 3) * m_tileSize - 144),
            72.0f, 144.0f
        };
    }

    // Parse tiles array
    m_rows.clear();
    std::string tilesBlk = extractBlock(txt, "tiles", '[', ']');
    size_t pos = 0;
    while (pos < tilesBlk.size()) {
        size_t q1 = tilesBlk.find('"', pos);
        if (q1 == std::string::npos) break;
        size_t q2 = tilesBlk.find('"', q1 + 1);
        if (q2 == std::string::npos) break;
        m_rows.push_back(tilesBlk.substr(q1 + 1, q2 - q1 - 1));
        pos = q2 + 1;
    }
    if (!m_rows.empty()) {
        m_height = static_cast<int>(m_rows.size());
        m_width  = static_cast<int>(m_rows[0].size());
    }

    // Parse enemies
    m_enemies.clear();
    for (const auto& obj : splitObjects(extractBlock(txt, "enemies", '[', ']'))) {
        EnemySpawn e;
        e.type = extractJsonString(obj, "type");
        e.tx   = extractJsonInt(obj, "x", 0);
        e.ty   = extractJsonInt(obj, "y", 0);
        e.patrolMin = extractJsonInt(obj, "patrol_min", e.tx - 3);
        e.patrolMax = extractJsonInt(obj, "patrol_max", e.tx + 3);
        if (!e.type.empty()) m_enemies.push_back(e);
    }

    // Parse allies
    m_allies.clear();
    for (const auto& obj : splitObjects(extractBlock(txt, "allies", '[', ']'))) {
        AllySpawn a;
        a.type = extractJsonString(obj, "type");
        a.tx   = extractJsonInt(obj, "x", 0);
        a.ty   = extractJsonInt(obj, "y", 0);
        if (!a.type.empty()) m_allies.push_back(a);
    }

    // Parse items
    m_items.clear();
    for (const auto& obj : splitObjects(extractBlock(txt, "items", '[', ']'))) {
        ItemSpawn it;
        it.type = extractJsonString(obj, "type");
        it.tx   = extractJsonInt(obj, "x", 0);
        it.ty   = extractJsonInt(obj, "y", 0);
        if (!it.type.empty()) m_items.push_back(it);
    }

    return !m_rows.empty();
}

char Level::tileAt(int tx, int ty) const {
    if (ty < 0 || ty >= m_height || tx < 0 || tx >= m_width) return '.';
    if (tx >= static_cast<int>(m_rows[ty].size())) return '.';
    return m_rows[ty][tx];
}

bool Level::isSolid(int tx, int ty) const {
    char c = tileAt(tx, ty);
    return (c == 'G' || c == 'D' || c == 'P');
}

bool Level::isOneWay(int tx, int ty) const {
    return tileAt(tx, ty) == 'B';
}

void Level::moveAndCollide(RectF& box, Vec2& vel, float dt, bool& onGround, bool dropThrough) const {
    const float ts = static_cast<float>(m_tileSize);
    onGround = false;

    // Horizontal axis
    box.x += vel.x * dt;
    if (box.x < 0.0f) {
        box.x = 0.0f;
        vel.x = 0.0f;
    } else if (box.x + box.w > pixelWidth()) {
        box.x = pixelWidth() - box.w;
        vel.x = 0.0f;
    }

    int topTile    = static_cast<int>(std::floor((box.y + 2.0f) / ts));
    int bottomTile = static_cast<int>(std::floor((box.y + box.h - 2.0f) / ts));

    if (vel.x > 0.0f) {
        int rightTile = static_cast<int>(std::floor((box.x + box.w) / ts));
        for (int ty = topTile; ty <= bottomTile; ++ty) {
            if (isSolid(rightTile, ty)) {
                box.x = rightTile * ts - box.w - 0.01f;
                vel.x = 0.0f;
                break;
            }
        }
    } else if (vel.x < 0.0f) {
        int leftTile = static_cast<int>(std::floor(box.x / ts));
        for (int ty = topTile; ty <= bottomTile; ++ty) {
            if (isSolid(leftTile, ty)) {
                box.x = (leftTile + 1) * ts + 0.01f;
                vel.x = 0.0f;
                break;
            }
        }
    }

    // Vertical axis
    float prevBottom = box.y + box.h;
    box.y += vel.y * dt;

    int leftTile  = static_cast<int>(std::floor((box.x + 3.0f) / ts));
    int rightTile = static_cast<int>(std::floor((box.x + box.w - 3.0f) / ts));

    if (vel.y >= 0.0f) {
        int footTile = static_cast<int>(std::floor((box.y + box.h) / ts));
        for (int tx = leftTile; tx <= rightTile; ++tx) {
            if (isSolid(tx, footTile)) {
                box.y = footTile * ts - box.h;
                vel.y = 0.0f;
                onGround = true;
                break;
            }
            if (!dropThrough && isOneWay(tx, footTile)) {
                float platTop = footTile * ts + 2.0f;
                if (prevBottom <= platTop + 10.0f && (box.y + box.h) >= platTop) {
                    box.y = platTop - box.h;
                    vel.y = 0.0f;
                    onGround = true;
                    break;
                }
            }
        }
    } else if (vel.y < 0.0f) {
        int headTile = static_cast<int>(std::floor(box.y / ts));
        for (int tx = leftTile; tx <= rightTile; ++tx) {
            if (isSolid(tx, headTile)) {
                box.y = (headTile + 1) * ts + 0.01f;
                vel.y = 0.0f;
                break;
            }
        }
    }
}

void Level::renderBackground(SDL_Renderer* r, float camX, float timeSec) const {
    // Pastel sky gradient
    for (int y = 0; y < SCREEN_H; y += 8) {
        float t = static_cast<float>(y) / static_cast<float>(SCREEN_H);
        Uint8 cr = static_cast<Uint8>(142 + t * 92);
        Uint8 cg = static_cast<Uint8>(214 + t * 34);
        Uint8 cb = static_cast<Uint8>(255 - t * 14);
        SDL_SetRenderDrawColor(r, cr, cg, cb, 255);
        SDL_Rect band{0, y, SCREEN_W, 8};
        SDL_RenderFillRect(r, &band);
    }

    // Soft sun
    drawFilledCircle(r, 1080, 110, 58, SDL_Color{255, 244, 175, 255});
    drawFilledCircle(r, 1080, 110, 42, SDL_Color{255, 252, 220, 255});

    // Parallax fluffy clouds (0.2x)
    float cloudScroll = camX * 0.20f + timeSec * 8.0f;
    for (int i = 0; i < 8; ++i) {
        int baseX = static_cast<int>(i * 260 - std::fmod(cloudScroll, 2080.0f));
        if (baseX < -180) baseX += 2080;
        int cy = 95 + (i % 3) * 48;
        drawFilledCircle(r, baseX - 30, cy + 8, 26, SDL_Color{255, 255, 255, 235});
        drawFilledCircle(r, baseX,      cy - 4, 34, SDL_Color{255, 255, 255, 245});
        drawFilledCircle(r, baseX + 34, cy + 6, 28, SDL_Color{255, 255, 255, 235});
    }

    // Far pastel hills (0.35x)
    float hillScroll = camX * 0.35f;
    for (int i = -1; i < 6; ++i) {
        int hx = static_cast<int>(i * 380 - std::fmod(hillScroll, 380.0f));
        drawFilledCircle(r, hx + 160, 650, 220, SDL_Color{154, 224, 152, 255});
    }

    // Near quilted hills (0.55x)
    float nearScroll = camX * 0.55f;
    for (int i = -1; i < 6; ++i) {
        int hx = static_cast<int>(i * 340 - std::fmod(nearScroll, 340.0f));
        drawFilledCircle(r, hx + 120, 690, 185, SDL_Color{124, 206, 128, 255});
    }
}

void Level::renderTiles(SDL_Renderer* r, AssetManager& assets, float camX, float camY, float timeSec) const {
    TextureEntry tGrass  = assets.getTexture("tile_grass");
    TextureEntry tDirt   = assets.getTexture("tile_dirt");
    TextureEntry tBridge = assets.getTexture("tile_bridge");
    TextureEntry tBlock  = assets.getTexture("tile_block");

    int startCol = std::max(0, static_cast<int>(camX / m_tileSize) - 1);
    int endCol   = std::min(m_width - 1, static_cast<int>((camX + SCREEN_W) / m_tileSize) + 2);

    for (int ty = 0; ty < m_height; ++ty) {
        for (int tx = startCol; tx <= endCol; ++tx) {
            char c = tileAt(tx, ty);
            if (c == '.') continue;
            SDL_FRect dst{
                static_cast<float>(tx * m_tileSize) - camX,
                static_cast<float>(ty * m_tileSize) - camY,
                static_cast<float>(m_tileSize) + 0.5f,
                static_cast<float>(m_tileSize) + 0.5f
            };
            SDL_Texture* tex = nullptr;
            if (c == 'G') tex = tGrass.tex;
            else if (c == 'D') tex = tDirt.tex;
            else if (c == 'B') tex = tBridge.tex;
            else if (c == 'P') tex = tBlock.tex;

            if (tex) {
                SDL_RenderCopyExF(r, tex, nullptr, &dst, 0.0, nullptr, SDL_FLIP_NONE);
            } else {
                SDL_SetRenderDrawColor(r, 180, 140, 100, 255);
                SDL_RenderFillRectF(r, &dst);
            }
        }
    }

    // Goal Flag (con ondeo suave subpixel)
    TextureEntry flag = assets.getTexture("flag_goal");
    if (flag.tex) {
        float wave = std::sin(timeSec * 4.5f) * 3.0f;
        double swayAngle = std::sin(timeSec * 3.2f) * 2.5;
        SDL_FRect dst{
            m_goalRect.x - camX,
            m_goalRect.y - camY + wave,
            m_goalRect.w,
            m_goalRect.h
        };
        SDL_FPoint pivot{ dst.w * 0.5f, dst.h };
        SDL_RenderCopyExF(r, flag.tex, nullptr, &dst, swayAngle, &pivot, SDL_FLIP_NONE);
    }
}
