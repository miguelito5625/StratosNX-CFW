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

    // Activar filtrado lineal antes de crear el renderer y cargar texturas
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "1");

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

    Game game;
    if (game.init(renderer)) {
        Uint64 freq = SDL_GetPerformanceFrequency();
        Uint64 last = SDL_GetPerformanceCounter();
        float accumulator = 0.0f;
        bool quitEvent = false;

        while (appletMainLoop() && !game.shouldQuit() && !quitEvent) {
            SDL_Event ev;
            while (SDL_PollEvent(&ev)) {
                if (ev.type == SDL_QUIT) {
                    quitEvent = true;
                    break;
                }
            }
            if (quitEvent) break;

            Uint64 now = SDL_GetPerformanceCounter();
            float frameDt = static_cast<float>(now - last) / static_cast<float>(freq);
            last = now;

            // Limitar delta time para evitar saltos fisicos si ocurre un tiron
            if (frameDt > MAX_FRAME_DT) frameDt = MAX_FRAME_DT;
            if (frameDt < 0.0f) frameDt = 0.0f;

            game.pollInput();
            accumulator += frameDt;

            int steps = 0;
            constexpr int MAX_SUBSTEPS = 4;
            while (accumulator >= FIXED_DT && steps < MAX_SUBSTEPS) {
                game.update(FIXED_DT);
                accumulator -= FIXED_DT;
                ++steps;
            }
            if (steps == MAX_SUBSTEPS) {
                accumulator = 0.0f;
            }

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
