#pragma once

#include <SDL.h>
#include <SDL_mixer.h>
#include <SDL_ttf.h>
#include <string>
#include <unordered_map>

struct TextureEntry {
    SDL_Texture* tex = nullptr;
    int w = 0;
    int h = 0;
};

class AssetManager {
public:
    bool init(SDL_Renderer* renderer);
    void shutdown();

    TextureEntry getTexture(const std::string& name);
    TTF_Font* getFont(int ptSize);

    void playMusic(const std::string& name, int loops = -1);
    void stopMusic();
    void playSfx(const std::string& name);

    void setMusicVolume(int percent);
    void setSfxVolume(int percent);

    void drawText(const std::string& text, int x, int y, int ptSize,
                  SDL_Color color, bool centered = false, bool shadow = true);

private:
    SDL_Texture* loadPngTexture(const std::string& fullPath, int& outW, int& outH);

    SDL_Renderer* m_renderer = nullptr;
    bool m_audioOk = false;
    std::string m_currentMusic;
    int m_musicVol = 80;
    int m_sfxVol = 90;

    std::unordered_map<std::string, TextureEntry> m_textures;
    std::unordered_map<int, TTF_Font*> m_fonts;
    std::unordered_map<std::string, Mix_Music*> m_music;
    std::unordered_map<std::string, Mix_Chunk*> m_sfx;
};
