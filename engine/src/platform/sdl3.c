#include "jungle/platform.h"
#include <SDL3/SDL.h>
#include <stdlib.h>

static SDL_Window   *g_window;
static SDL_Renderer *g_renderer;
static SDL_Texture  *g_texture;
static uint32_t     *g_scratch;      /* w*h ARGB expansion buffer */
static int           g_w, g_h;

bool plat_init(int w, int h, const char *title) {
    if (!SDL_Init(SDL_INIT_VIDEO)) return false;
    if (!SDL_CreateWindowAndRenderer(title, w, h, 0, &g_window, &g_renderer)) return false;
    g_texture = SDL_CreateTexture(g_renderer, SDL_PIXELFORMAT_ARGB8888,
                                  SDL_TEXTUREACCESS_STREAMING, w, h);
    if (!g_texture) return false;
    g_scratch = malloc((size_t)w * h * sizeof *g_scratch);
    if (!g_scratch) return false;
    g_w = w; g_h = h;
    return true;
}

void plat_present(const uint8_t *indices, int pitch, const jg_lut *lut) {
    for (int y = 0; y < g_h; y++) {
        const uint8_t *row = indices + (size_t)y * pitch;
        uint32_t *dst = g_scratch + (size_t)y * g_w;
        for (int x = 0; x < g_w; x++) dst[x] = lut->argb[row[x]];
    }
    SDL_UpdateTexture(g_texture, NULL, g_scratch, g_w * (int)sizeof *g_scratch);
    SDL_RenderClear(g_renderer);
    SDL_RenderTexture(g_renderer, g_texture, NULL, NULL);
    SDL_RenderPresent(g_renderer);
}

bool plat_poll(jg_event *out) {
    SDL_Event ev;
    if (!SDL_PollEvent(&ev)) { out->kind = JG_EVENT_NONE; return false; }
    if (ev.type == SDL_EVENT_QUIT) { out->kind = JG_EVENT_QUIT; return true; }
    if (ev.type == SDL_EVENT_KEY_DOWN && ev.key.key == SDLK_ESCAPE) {
        out->kind = JG_EVENT_QUIT; return true;
    }
    out->kind = JG_EVENT_NONE;
    return true;
}

uint32_t plat_ticks_ms(void) { return (uint32_t)SDL_GetTicks(); }

void plat_quit(void) {
    free(g_scratch); g_scratch = NULL;
    if (g_texture)  SDL_DestroyTexture(g_texture);
    if (g_renderer) SDL_DestroyRenderer(g_renderer);
    if (g_window)   SDL_DestroyWindow(g_window);
    SDL_Quit();
}
