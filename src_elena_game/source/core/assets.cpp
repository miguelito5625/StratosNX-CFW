#include "core/assets.hpp"

#include <algorithm>
#include <cstdio>
#include <vector>

#ifdef HAVE_SDL2_IMAGE
#include <SDL_image.h>
#else
#include <png.h>
#endif

bool AssetManager::init(SDL_Renderer* renderer) {
    m_renderer = renderer;

    if (TTF_Init() != 0) {
        return false;
    }

#ifdef HAVE_SDL2_IMAGE
    IMG_Init(IMG_INIT_PNG);
#endif

    if (Mix_OpenAudio(22050, AUDIO_S16SYS, 2, 1024) == 0) {
        Mix_AllocateChannels(16);
        m_audioOk = true;
    } else {
        m_audioOk = false;
    }

    // Preload common fonts
    getFont(20);
    getFont(26);
    getFont(32);
    getFont(44);
    getFont(54);

    return true;
}

void AssetManager::shutdown() {
    if (m_audioOk) {
        Mix_HaltMusic();
        Mix_HaltChannel(-1);
        for (auto& kv : m_music) {
            if (kv.second) Mix_FreeMusic(kv.second);
        }
        for (auto& kv : m_sfx) {
            if (kv.second) Mix_FreeChunk(kv.second);
        }
        m_music.clear();
        m_sfx.clear();
        Mix_CloseAudio();
        m_audioOk = false;
    }

    for (auto& kv : m_textures) {
        if (kv.second.tex) SDL_DestroyTexture(kv.second.tex);
    }
    m_textures.clear();

    for (auto& kv : m_fonts) {
        if (kv.second) TTF_CloseFont(kv.second);
    }
    m_fonts.clear();

#ifdef HAVE_SDL2_IMAGE
    IMG_Quit();
#endif
    TTF_Quit();
}

SDL_Texture* AssetManager::loadPngTexture(const std::string& fullPath, int& outW, int& outH) {
#ifdef HAVE_SDL2_IMAGE
    SDL_Surface* surf = IMG_Load(fullPath.c_str());
    if (!surf) return nullptr;
    outW = surf->w;
    outH = surf->h;
    SDL_Texture* tex = SDL_CreateTextureFromSurface(m_renderer, surf);
    SDL_FreeSurface(surf);
    if (tex) {
        SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
        SDL_SetTextureScaleMode(tex, SDL_ScaleModeLinear);
    }
    return tex;
#else
    FILE* fp = std::fopen(fullPath.c_str(), "rb");
    if (!fp) return nullptr;

    png_structp png = png_create_read_struct(PNG_LIBPNG_VER_STRING, nullptr, nullptr, nullptr);
    if (!png) { std::fclose(fp); return nullptr; }

    png_infop info = png_create_info_struct(png);
    if (!info) {
        png_destroy_read_struct(&png, nullptr, nullptr);
        std::fclose(fp);
        return nullptr;
    }

    if (setjmp(png_jmpbuf(png))) {
        png_destroy_read_struct(&png, &info, nullptr);
        std::fclose(fp);
        return nullptr;
    }

    png_init_io(png, fp);
    png_read_info(png, info);

    png_uint_32 width  = png_get_image_width(png, info);
    png_uint_32 height = png_get_image_height(png, info);
    png_byte color_type = png_get_color_type(png, info);
    png_byte bit_depth  = png_get_bit_depth(png, info);

    if (bit_depth == 16) png_set_strip_16(png);
    if (color_type == PNG_COLOR_TYPE_PALETTE) png_set_palette_to_rgb(png);
    if (color_type == PNG_COLOR_TYPE_GRAY && bit_depth < 8) png_set_expand_gray_1_2_4_to_8(png);
    if (png_get_valid(png, info, PNG_INFO_tRNS)) png_set_tRNS_to_alpha(png);
    if (color_type == PNG_COLOR_TYPE_RGB || color_type == PNG_COLOR_TYPE_GRAY || color_type == PNG_COLOR_TYPE_PALETTE) {
        png_set_filler(png, 0xFF, PNG_FILLER_AFTER);
    }
    if (color_type == PNG_COLOR_TYPE_GRAY || color_type == PNG_COLOR_TYPE_GRAY_ALPHA) {
        png_set_gray_to_rgb(png);
    }

    png_read_update_info(png, info);

    std::vector<uint8_t> pixels(width * height * 4);
    std::vector<png_bytep> rows(height);
    for (png_uint_32 y = 0; y < height; ++y) {
        rows[y] = pixels.data() + y * width * 4;
    }
    png_read_image(png, rows.data());
    png_destroy_read_struct(&png, &info, nullptr);
    std::fclose(fp);

    SDL_Surface* surf = SDL_CreateRGBSurfaceFrom(
        pixels.data(),
        static_cast<int>(width),
        static_cast<int>(height),
        32,
        static_cast<int>(width * 4),
#if SDL_BYTEORDER == SDL_BIG_ENDIAN
        0xFF000000, 0x00FF0000, 0x0000FF00, 0x000000FF
#else
        0x000000FF, 0x0000FF00, 0x00FF0000, 0xFF000000
#endif
    );
    if (!surf) return nullptr;

    SDL_Texture* tex = SDL_CreateTextureFromSurface(m_renderer, surf);
    SDL_FreeSurface(surf);
    if (tex) {
        SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
        SDL_SetTextureScaleMode(tex, SDL_ScaleModeLinear);
        outW = static_cast<int>(width);
        outH = static_cast<int>(height);
    }
    return tex;
#endif
}

TextureEntry AssetManager::getTexture(const std::string& name) {
    auto it = m_textures.find(name);
    if (it != m_textures.end()) return it->second;

    TextureEntry entry;
    std::string path = "romfs:/sprites/" + name + ".png";
    entry.tex = loadPngTexture(path, entry.w, entry.h);
    m_textures[name] = entry;
    return entry;
}

TTF_Font* AssetManager::getFont(int ptSize) {
    auto it = m_fonts.find(ptSize);
    if (it != m_fonts.end()) return it->second;
    TTF_Font* f = TTF_OpenFont("romfs:/fonts/font.ttf", ptSize);
    m_fonts[ptSize] = f;
    return f;
}

void AssetManager::playMusic(const std::string& name, int loops) {
    if (!m_audioOk) return;
    if (m_currentMusic == name && Mix_PlayingMusic()) return;

    auto it = m_music.find(name);
    Mix_Music* mus = nullptr;
    if (it != m_music.end()) {
        mus = it->second;
    } else {
        std::string path = "romfs:/audio/" + name + ".wav";
        mus = Mix_LoadMUS(path.c_str());
        m_music[name] = mus;
    }

    if (mus) {
        m_currentMusic = name;
        Mix_VolumeMusic((m_musicVol * MIX_MAX_VOLUME) / 100);
        Mix_PlayMusic(mus, loops);
    }
}

void AssetManager::stopMusic() {
    if (!m_audioOk) return;
    Mix_HaltMusic();
    m_currentMusic.clear();
}

void AssetManager::playSfx(const std::string& name) {
    if (!m_audioOk || m_sfxVol <= 0) return;

    auto it = m_sfx.find(name);
    Mix_Chunk* chunk = nullptr;
    if (it != m_sfx.end()) {
        chunk = it->second;
    } else {
        std::string path = "romfs:/audio/" + name + ".wav";
        chunk = Mix_LoadWAV(path.c_str());
        m_sfx[name] = chunk;
    }

    if (chunk) {
        Mix_VolumeChunk(chunk, (m_sfxVol * MIX_MAX_VOLUME) / 100);
        Mix_PlayChannel(-1, chunk, 0);
    }
}

void AssetManager::setMusicVolume(int percent) {
    m_musicVol = std::clamp(percent, 0, 100);
    if (m_audioOk) {
        Mix_VolumeMusic((m_musicVol * MIX_MAX_VOLUME) / 100);
    }
}

void AssetManager::setSfxVolume(int percent) {
    m_sfxVol = std::clamp(percent, 0, 100);
}

void AssetManager::drawText(const std::string& text, int x, int y, int ptSize,
                            SDL_Color color, bool centered, bool shadow) {
    if (text.empty()) return;
    TTF_Font* font = getFont(ptSize);
    if (!font) return;

    auto renderOnce = [&](int dx, int dy, SDL_Color c) {
        SDL_Surface* surf = TTF_RenderUTF8_Blended(font, text.c_str(), c);
        if (!surf) return;
        SDL_Texture* tex = SDL_CreateTextureFromSurface(m_renderer, surf);
        if (tex) {
            SDL_FRect dst{
                static_cast<float>(x + dx) - (centered ? static_cast<float>(surf->w) * 0.5f : 0.0f),
                static_cast<float>(y + dy),
                static_cast<float>(surf->w),
                static_cast<float>(surf->h)
            };
            SDL_RenderCopyExF(m_renderer, tex, nullptr, &dst, 0.0, nullptr, SDL_FLIP_NONE);
            SDL_DestroyTexture(tex);
        }
        SDL_FreeSurface(surf);
    };

    if (shadow) {
        renderOnce(2, 2, SDL_Color{35, 22, 48, 195});
    }
    renderOnce(0, 0, color);
}
