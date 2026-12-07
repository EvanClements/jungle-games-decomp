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

/* Map the SDL keycode to the Windows VK codes the game scripts use. */
static uint16_t sdl_to_vk(SDL_Keycode k) {
    switch (k) {
    case SDLK_LEFT:   return 0x25;
    case SDLK_RIGHT:  return 0x27;
    case SDLK_UP:     return 0x26;
    case SDLK_DOWN:   return 0x28;
    case SDLK_X:      return 0x58;
    case SDLK_Z:      return 0x5A;
    case SDLK_C:      return 0x43;
    case SDLK_1:      return 0x31;
    case SDLK_2:      return 0x32;
    case SDLK_COMMA:  return 0xBC;
    case SDLK_PERIOD: return 0xBE;
    case SDLK_SLASH:  return 0xBF;
    case SDLK_SPACE:  return 0x20;
    case SDLK_RETURN:
    case SDLK_KP_ENTER: return 0x0D;
    default:          return 0;
    }
}

bool plat_poll(jg_event *out) {
    SDL_Event ev;
    if (!SDL_PollEvent(&ev)) { out->kind = JG_EVENT_NONE; return false; }
    if (ev.type == SDL_EVENT_QUIT) { out->kind = JG_EVENT_QUIT; return true; }
    if (ev.type == SDL_EVENT_KEY_DOWN || ev.type == SDL_EVENT_KEY_UP) {
        uint16_t vk = sdl_to_vk(ev.key.key);
        if (ev.key.key == SDLK_ESCAPE && ev.type == SDL_EVENT_KEY_DOWN) {
            out->kind = JG_EVENT_QUIT; return true;
        }
        if (vk != 0) {
            out->kind = JG_EVENT_KEY;
            out->key = vk;
            out->pressed = (ev.type == SDL_EVENT_KEY_DOWN);
            return true;
        }
    }
    if (ev.type == SDL_EVENT_MOUSE_MOTION) {
        /* The window is created 1:1 at plat_init (no logical scaling), so the
           window coordinate is already a frame-buffer coordinate. A drag
           outside the window yields coordinates off the frame; the hover hit
           test simply misses there, which is the intended behaviour. */
        out->kind = JG_EVENT_MOUSE;
        out->x = (int16_t)SDL_lroundf(ev.motion.x);
        out->y = (int16_t)SDL_lroundf(ev.motion.y);
        return true;
    }
    if (ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN ||
        ev.type == SDL_EVENT_MOUSE_BUTTON_UP) {
        /* Left/right only: FUN_1008_f1c8 maps WM_LBUTTONDOWN/UP and
           WM_RBUTTONDOWN/UP and has no middle-button case. The button event
           carries its own position, so a click without a preceding motion
           still lands where the user clicked. */
        if (ev.button.button != SDL_BUTTON_LEFT &&
            ev.button.button != SDL_BUTTON_RIGHT) {
            out->kind = JG_EVENT_NONE;
            return true;
        }
        out->kind = JG_EVENT_MOUSE_BUTTON;
        out->button = (ev.button.button == SDL_BUTTON_LEFT) ? 1 : 2;
        out->pressed = (ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN);
        out->x = (int16_t)SDL_lroundf(ev.button.x);
        out->y = (int16_t)SDL_lroundf(ev.button.y);
        return true;
    }
    out->kind = JG_EVENT_NONE;
    return true;
}

uint32_t plat_ticks_ms(void) { return (uint32_t)SDL_GetTicks(); }

/* --- audio playback --------------------------------------------------- */
static SDL_AudioStream *g_astream;

bool plat_audio_init(void) {
    if (!SDL_Init(SDL_INIT_AUDIO)) return false;
    SDL_AudioSpec spec;
    spec.format = SDL_AUDIO_S16;
    spec.channels = 1;
    spec.freq = 22050;
    g_astream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK,
                                          &spec, NULL, NULL);
    if (!g_astream) return false;
    SDL_ResumeAudioStreamDevice(g_astream);
    return true;
}

void plat_audio_play(const int16_t *pcm, size_t bytes) {
    if (!g_astream) return;
    SDL_PutAudioStreamData(g_astream, pcm, (int)bytes);
}

size_t plat_audio_queued(void) {
    if (!g_astream) return 0;
    int queued = SDL_GetAudioStreamQueued(g_astream);
    return queued > 0 ? (size_t)queued : 0;
}

void plat_audio_quit(void) {
    if (g_astream) { SDL_DestroyAudioStream(g_astream); g_astream = NULL; }
}

void plat_quit(void) {
    plat_audio_quit();
    free(g_scratch); g_scratch = NULL;
    if (g_texture)  SDL_DestroyTexture(g_texture);
    if (g_renderer) SDL_DestroyRenderer(g_renderer);
    if (g_window)   SDL_DestroyWindow(g_window);
    SDL_Quit();
}
