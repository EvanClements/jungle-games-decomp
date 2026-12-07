#ifndef JG_PLATFORM_H
#define JG_PLATFORM_H
#include <stdbool.h>
#include <stdint.h>
#include "jungle/palette.h"

typedef enum { JG_EVENT_NONE = 0, JG_EVENT_QUIT, JG_EVENT_KEY, JG_EVENT_MOUSE,
               JG_EVENT_MOUSE_BUTTON }
    jg_event_kind;
typedef struct {
    jg_event_kind kind;
    uint16_t key;      /* game key code (Windows VK) for JG_EVENT_KEY */
    bool     pressed;
    int16_t  x, y;     /* pointer position for the mouse events */
    uint8_t  button;   /* JG_EVENT_MOUSE_BUTTON: 1 = left, 2 = right */
} jg_event;

/* Create a window of w x h. Returns false on failure. */
bool     plat_init(int w, int h, const char *title);

/* Present one indexed frame: indices is a w*h (row pitch = `pitch`) buffer of
   palette indices; the backend expands via lut and puts it on screen. */
void     plat_present(const uint8_t *indices, int pitch, const jg_lut *lut);

/* Pop one pending event; returns false when the queue is empty. Escape and
   window-close both surface as JG_EVENT_QUIT; key presses/releases surface as
   JG_EVENT_KEY with a Windows VK key code; pointer motion surfaces as
   JG_EVENT_MOUSE with the position in frame-buffer coordinates (the window is
   1:1 with the frame, so no scaling is applied); left/right button presses
   and releases surface as JG_EVENT_MOUSE_BUTTON with the same coordinates and
   want `button` 1 (left) or 2 (right). The middle button is not reported:
   the original's window proc does not handle it. */
bool     plat_poll(jg_event *out);

uint32_t plat_ticks_ms(void);
void     plat_quit(void);

/* --- audio playback (22050 Hz mono 16-bit) --------------------------- */
bool     plat_audio_init(void);
void     plat_audio_play(const int16_t *pcm, size_t bytes);

/* Bytes queued in the sink but not played yet. The caller paces the scene's
   mixer by this backlog, so the sink itself never produces audio. */
size_t   plat_audio_queued(void);

void     plat_audio_quit(void);

#endif
