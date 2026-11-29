#include "core/types.hpp"
#include "game/game.hpp"

#include <SDL.h>
#include <cstdlib>
#include <ctime>
#include <switch.h>

int main(int argc, char* argv[]) {
    (void)argc;
    (void)argv;

    Result rc = romfsInit();
    if (R_FAILED(rc)) {
        return 1;
    }

    std::srand(static_cast<unsigned int>(std::time(nullptr)));

    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO) != 0) {
        romfsExit();
        return 1;
    }

    SDL_Window* window = SDL_CreateWindow(
        "Elena a Traves del Mundo de Peluche",
        SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
        SCREEN_W, SCREEN_H,
        SDL_WINDOW_SHOWN
    );
    if (!window) {
        SDL_Quit();
        romfsExit();
        return 1;
    }

    SDL_Renderer* renderer = SDL_CreateRenderer(
        window, -1,
        SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC
    );
    if (!renderer) {
        SDL_DestroyWindow(window);
        SDL_Quit();
        romfsExit();
        return 1;
    }

    SDL_RenderSetLogicalSize(renderer, SCREEN_W, SCREEN_H);
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "1");

    Game game;
    if (game.init(renderer)) {
        Uint64 freq = SDL_GetPerformanceFrequency();
        Uint64 last = SDL_GetPerformanceCounter();

        while (appletMainLoop() && !game.shouldQuit()) {
            SDL_Event ev;
            while (SDL_PollEvent(&ev)) {
                if (ev.type == SDL_QUIT) {
                    break;
                }
            }

            Uint64 now = SDL_GetPerformanceCounter();
            float dt = static_cast<float>(now - last) / static_cast<float>(freq);
            last = now;
            if (dt > 0.05f) dt = 0.05f;
            if (dt < 0.001f) dt = FIXED_DT;

            game.update(dt);
            game.render();
        }
        game.shutdown();
    }

    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();
    romfsExit();
    return 0;
}
