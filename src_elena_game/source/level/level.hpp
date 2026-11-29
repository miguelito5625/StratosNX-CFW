#pragma once

#include "core/types.hpp"
#include "core/assets.hpp"
#include <SDL.h>
#include <string>
#include <vector>

struct EnemySpawn {
    std::string type;
    int tx = 0;
    int ty = 0;
    int patrolMin = 0;
    int patrolMax = 0;
};

struct AllySpawn {
    std::string type;
    int tx = 0;
    int ty = 0;
};

struct ItemSpawn {
    std::string type;
    int tx = 0;
    int ty = 0;
};

class Level {
public:
    bool loadFromJson(const std::string& path);

    int tileSize() const { return m_tileSize; }
    int widthTiles() const { return m_width; }
    int heightTiles() const { return m_height; }
    float pixelWidth() const { return static_cast<float>(m_width * m_tileSize); }
    float pixelHeight() const { return static_cast<float>(m_height * m_tileSize); }
    const std::string& name() const { return m_name; }

    Vec2 spawnPos() const { return m_spawnPos; }
    RectF goalRect() const { return m_goalRect; }

    const std::vector<EnemySpawn>& enemySpawns() const { return m_enemies; }
    const std::vector<AllySpawn>& allySpawns() const { return m_allies; }
    const std::vector<ItemSpawn>& itemSpawns() const { return m_items; }

    char tileAt(int tx, int ty) const;
    bool isSolid(int tx, int ty) const;
    bool isOneWay(int tx, int ty) const;

    void moveAndCollide(RectF& box, Vec2& vel, float dt, bool& onGround, bool dropThrough = false) const;

    void renderBackground(SDL_Renderer* renderer, float camX, float timeSec) const;
    void renderTiles(SDL_Renderer* renderer, AssetManager& assets, float camX, float camY, float timeSec) const;

private:
    std::string m_name = "Nivel 1";
    int m_tileSize = 48;
    int m_width = 0;
    int m_height = 0;
    std::vector<std::string> m_rows;

    Vec2 m_spawnPos{144.0f, 480.0f};
    RectF m_goalRect{0.0f, 0.0f, 64.0f, 144.0f};

    std::vector<EnemySpawn> m_enemies;
    std::vector<AllySpawn> m_allies;
    std::vector<ItemSpawn> m_items;
};
