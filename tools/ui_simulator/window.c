/* SPDX-License-Identifier: MIT */
#define SDL_MAIN_HANDLED
#include <SDL.h>

#include "window.h"

#include "bharat/ui/theme.h"
#include "bharat_shell.h"
#include "lvgl.h"

#include <stdio.h>

static uint32_t to_lvgl_key(const SDL_Keysym *key) {
    switch (key->sym) {
    case SDLK_TAB: return (key->mod & KMOD_SHIFT) != 0 ? LV_KEY_PREV : LV_KEY_NEXT;
    case SDLK_RETURN:
    case SDLK_KP_ENTER:
    case SDLK_SPACE: return LV_KEY_ENTER;
    case SDLK_ESCAPE:
    case SDLK_BACKSPACE: return LV_KEY_ESC;
    case SDLK_UP: return LV_KEY_UP;
    case SDLK_DOWN: return LV_KEY_DOWN;
    case SDLK_LEFT: return LV_KEY_LEFT;
    case SDLK_RIGHT: return LV_KEY_RIGHT;
    default: return 0;
    }
}

/* Small screens are enlarged, large ones are made to fit on the monitor. */
static void fit_window(SDL_Window *window, SDL_Renderer *renderer, SDL_Texture **texture) {
    uint32_t width, height;
    SDL_Rect room = {0, 0, 1280, 800};
    (void)bh_sim_screen(&width, &height);
    (void)SDL_GetDisplayUsableBounds(SDL_GetWindowDisplayIndex(window), &room);
    int scale = 1;
    while ((int)width * (scale + 1) <= 720 && (int)height * (scale + 1) <= 720) ++scale;
    float shown = (float)scale;
    while ((float)width * shown > (float)room.w || (float)height * shown > (float)(room.h - 40)) shown *= 0.95F;
    SDL_SetWindowSize(window, (int)((float)width * shown), (int)((float)height * shown));
    SDL_SetWindowPosition(window, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED);
    SDL_RenderSetLogicalSize(renderer, (int)width, (int)height);
    if (*texture != NULL) SDL_DestroyTexture(*texture);
    *texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_XRGB8888, SDL_TEXTUREACCESS_STREAMING, (int)width,
                                 (int)height);
}

int bh_sim_window(const bh_sim_profile_t *profile, bh_sim_scenario_t scenario) {
    size_t profile_count;
    const bh_sim_profile_t *profiles = bh_sim_profiles(&profile_count);
    SDL_SetMainReady();
    if (SDL_Init(SDL_INIT_VIDEO) != 0) {
        fprintf(stderr, "SDL cannot open a window: %s\n", SDL_GetError());
        return 1;
    }
    SDL_Window *window = SDL_CreateWindow("Bharat-OS simulator", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, 800,
                                          480, SDL_WINDOW_RESIZABLE);
    SDL_Renderer *renderer = window != NULL ? SDL_CreateRenderer(window, -1, 0) : NULL;
    SDL_Texture *texture = NULL;
    if (renderer == NULL) {
        fprintf(stderr, "SDL cannot open a window: %s\n", SDL_GetError());
        SDL_Quit();
        return 1;
    }
    fit_window(window, renderer, &texture);
    puts("Tab or arrows: move   Enter: open   Esc: back   Mouse wheel: rotary knob\n"
         "F2: next theme   F3: next device   F12: screenshot");

    uint32_t last = SDL_GetTicks(), shots = 0;
    bool running = true;
    while (running) {
        SDL_Event event;
        while (SDL_PollEvent(&event) != 0) {
            switch (event.type) {
            case SDL_QUIT: running = false; break;
            case SDL_MOUSEMOTION: bh_sim_pointer(event.motion.x, event.motion.y, (event.motion.state & SDL_BUTTON_LMASK) != 0); break;
            case SDL_MOUSEBUTTONDOWN:
            case SDL_MOUSEBUTTONUP:
                if (event.button.button == SDL_BUTTON_LEFT) {
                    bh_sim_pointer(event.button.x, event.button.y, event.type == SDL_MOUSEBUTTONDOWN);
                }
                break;
            case SDL_MOUSEWHEEL: bh_sim_wheel(-event.wheel.y); break;
            case SDL_KEYDOWN:
                if (event.key.keysym.sym == SDLK_F2 && profile->format != BH_SIM_MONO1) {
                    (void)bh_theme_select((bh_theme_id_t)((bh_theme_selected() + 1U) % BH_THEME_COUNT));
                    bh_shell_reload();
                } else if (event.key.keysym.sym == SDLK_F3) {
                    profile = &profiles[((size_t)(profile - profiles) + 1U) % profile_count];
                    if (!bh_sim_open(profile, 0, 0, scenario)) running = false;
                    fit_window(window, renderer, &texture);
                } else if (event.key.keysym.sym == SDLK_F12) {
                    char name[64];
                    (void)snprintf(name, sizeof(name), "bharat-%s-%u.png", profile->name, (unsigned)++shots);
                    printf("%s %s\n", bh_sim_capture(name) ? "Saved" : "Could not save", name);
                }
                if (to_lvgl_key(&event.key.keysym) != 0U) bh_sim_key(to_lvgl_key(&event.key.keysym), true);
                break;
            case SDL_KEYUP:
                if (to_lvgl_key(&event.key.keysym) != 0U) bh_sim_key(to_lvgl_key(&event.key.keysym), false);
                break;
            default: break;
            }
        }
        const uint32_t now = SDL_GetTicks();
        if (now - last >= 10U) {
            bh_sim_run((now - last) / 10U * 10U);
            last += (now - last) / 10U * 10U;
        }
        uint32_t width, height;
        const uint32_t *pixels = bh_sim_screen(&width, &height);
        (void)SDL_UpdateTexture(texture, NULL, pixels, (int)(width * sizeof(*pixels)));
        (void)SDL_RenderClear(renderer);
        (void)SDL_RenderCopy(renderer, texture, NULL, NULL);
        SDL_RenderPresent(renderer);
        SDL_Delay(10);
    }
    SDL_DestroyTexture(texture);
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 0;
}
