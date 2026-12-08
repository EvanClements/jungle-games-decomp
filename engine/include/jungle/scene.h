#ifndef JG_SCENE_H
#define JG_SCENE_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "jungle/assets.h"
#include "jungle/audio.h"
#include "jungle/container.h"
#include "jungle/error.h"
#include "jungle/residency.h"
#include "jungle/runtime.h"

/* A loaded scene: one 7L container plus the live script runtime that executes
   it. This is the top-level glue between the Resource library (container) and
   the script interpreter (runtime). v1 covers variable initialisation (slot 3)
   and running the main type-14 command stream; sprite/audio effect wiring is
   the caller's job through jg_runtime_ops. */

typedef struct jg_scene jg_scene;

/* Audio. A scene owns a jg_mixer: tag 0x08 (A_029) points the channel global
   at one type-7 resource and takes the 0x4032 start path (which applies the
   playback-priority gate), builtin 112 (A_025) pauses/resumes it through the
   operand -- 1 = waveOutRestart, 0 = waveOutPause -- and the A_037/A_039/A_008
   records stop it. The scene only produces PCM; the caller paces it against
   the platform sink. */

/* Mix up to `frames` frames of 22050 Hz mono 16-bit PCM from the scene's
   mixer. Returns the frame count actually written (0 when nothing is
   playing). */
size_t       jg_scene_audio_mix(jg_scene *s, int16_t *dst, size_t frames);

/* Stop/free the active channel's voice (A_012). */
void         jg_scene_audio_stop(jg_scene *s);

/* Rewind the active channel to byte 0 and zero its decoder state (chan+0x5C). */
void         jg_scene_audio_rewind(jg_scene *s);

jg_scene    *jg_scene_open(const char *path, jg_error *e);
void         jg_scene_close(jg_scene *s);

/* Attach a converted asset set (jungle/assets.h) opened from the manifest that
   `tools/assets7l.py export` wrote next to this container's PNGs. From then on
   every type-1 sprite the scene draws -- objects, kind-2 parts, the tag-0x06
   backdrop and the pixel hit tests -- is read from the manifest and its
   paletted PNGs instead of the container's RLE, and jg_scene_palette() prefers
   the manifest's palette. The container stays open: scripts, objects and audio
   are still its. Nothing is copied, so `a` must outlive the scene (or be
   detached by passing NULL); a scene with no assets behaves exactly as
   before. Returns false (with a reason) when the set has no entry for a
   resource the scene has already bound -- call it right after jg_scene_open. */
bool         jg_scene_attach_assets(jg_scene *s, jg_assets *a, jg_error *e);

/* The palette to render with: 4 bytes per entry (R,G,B,0) in container order.
   The manifest's copy when assets are attached (it is the container's, taken at
   export time), else the container's slot 6. Never NULL for an open scene. */
const jg_blob *jg_scene_palette(const jg_scene *s);

/* The sprite-residency ledger: what the scene is holding, with the arena
   budget (0 = unlimited, the shipped stage-1 default). Deliberately exposed so
   the headless dump and the tests can report the peak the original's
   WINMALLOC would have had to satisfy -- see jungle/residency.h. */
const jg_residency *jg_scene_residency(const jg_scene *s);

jg_container *jg_scene_container(jg_scene *s);
jg_runtime  *jg_scene_runtime(jg_scene *s);

/* Number of script-function calls (expr token 0x0D) executed so far. */
size_t       jg_scene_script_calls(const jg_scene *s);

/* Interpreter faults that mean the port diverged from the original: failed
   script executions (bad record, stack underflow, the 1,000,000-step cap), the
   0x1E-deep nesting cap the original treats as fatal error 0x6A, and
   locals-window exhaustion. Shipped content must stay at 0 for all 13
   containers -- test_scene asserts it. */
size_t       jg_scene_script_errors(const jg_scene *s);

/* Calls through a word that is not a type-14 handle. The original no-ops on
   those (FUN_1008_cfe2 -> FUN_1008_669c(0xE, uid) returns 0), so these are
   faithful, not faults; shipped JUNGHIPP has two. */
size_t       jg_scene_script_noops(const jg_scene *s);

/* The first fault, human readable ("fn=2432: exec failed: script: step limit
   (1000000) exceeded"), or "" when there is none. */
const char  *jg_scene_script_error(const jg_scene *s);

/* Load slot 3 {u16 uid, u16 init} pairs into the runtime variable store.
   Idempotent; a scene with an empty slot 3 simply loads nothing. */
jg_status    jg_scene_load_inits(jg_scene *s, jg_error *e);

/* Populate the runtime string pool (the 128-byte slots builtin 57 resolves
   its operands through), called by jg_scene_open after the slot-3 inits.

   CONDITIONAL ON AN OPEN DECODE: nothing in the shipped containers proves who
   writes the pool, so the default policy populates NOTHING -- every slot is
   "" and both operands of every shipped strcmp compare equal. The
   names-table hypothesis (container slot 4) exists behind a compiled-in
   `strings_from_names` field in scene.c, which is `false` and unverified --
   enabling it currently requires a source edit. Do not treat the default as
   the original's behaviour. See findings/string_builtin.md sections 3.3, 5.3
   and risk R1. */
jg_status    jg_scene_load_strings(jg_scene *s, jg_error *e);

/* Locate the type-14 resource at slot-5-relative offset `slot5_off`. */
bool         jg_scene_find_script(const jg_scene *s, uint32_t slot5_off,
                                  size_t *index_out);

/* Run the main command stream (the type-14 resource at slot-5 offset 0).
   retval may be NULL. */
jg_status    jg_scene_run_main(jg_scene *s, int32_t *retval, jg_error *e);

/* Run one script function by container index with no arguments (diagnostic
   aid -- see the note at the definition in scene.c). */
void         jg_scene_run_script(jg_scene *s, uint16_t index);

/* Model the original's WM_ACTIVATEAPP focus gain (JUNGLE.EXE 1008:edbc): run
   the script registered by the scene's tag-0x1D record. The menu's idle
   chain begins here; call once after jg_scene_run_main. A second call is a
   no-op (the original only acts when the focus state changes). */
void         jg_scene_focus(jg_scene *s);

/* Render every visible sprite object into an indexed frame buffer of w x h
   (row pitch = `pitch`). Transparent pixels (index 0) are left untouched.
   Returns the number of sprites drawn. Positions are the v1 defaults
   (hot-spot at 0,0) until the sprite-position records are wired. */
size_t       jg_scene_render(jg_scene *s, uint8_t *frame, int w, int h,
                             int pitch);

/* Dirty-rect render: erase each object's previous + current bounding rect by
   copying from `backdrop` (same w x h, row pitch `pitch`), then redraw only
   the visible objects whose current rect overlaps a dirty rect. `frame` is
   the composited output. Returns the number of sprites drawn. */
size_t       jg_scene_render_dirty(jg_scene *s, uint8_t *frame, int w, int h,
                                   int pitch, const uint8_t *backdrop);

/* Advance the scene clock to now_ms, fire expired timers, and run their bound
   script functions. Also drains the deferred script-event queue (tag-0x1E
   posts and the mouse-over notifications queued by jg_scene_set_mouse) at the
   point JUNGLE.EXE's main loop drains it. Returns the number of timer handlers
   that fired. */
size_t       jg_scene_tick(jg_scene *s, uint32_t now_ms);

/* Per-frame object pass (S_001 skeleton): timer-driven frame advance, the
   type-13 behaviour tick, and the kinds-7/12 immediate-step tail. Returns the
   number of timer firings plus the number of objects whose anchor moved. */
size_t       jg_scene_animate(jg_scene *s, uint32_t now_ms);

/* Dispatch a key event through the 0x0C event table. vk is a Windows VK code;
   slot 0 is the key-down handler and slot 1 the key-up handler (best-effort
   mapping -- see findings). Runs the bound script function, if any. Returns
   the number of handlers fired (0 or 1). */
size_t       jg_scene_dispatch_key(jg_scene *s, uint16_t vk, bool pressed);

/* Report the pointer position from the player's event pump, in playfield
   (frame buffer) coordinates. This is builtin 111's mouse seam: while a
   mouse-over handler is registered it hit-tests this point and queues the
   enter/leave notifications that jg_scene_tick dispatches. Clicks are a
   separate seam: jg_scene_mouse_button. */
void         jg_scene_set_mouse(jg_scene *s, int16_t x, int16_t y);

/* A mouse button went down (pressed) or up at a playfield point. Button down
   posts the click event of the object under the point -- or of the first
   enabled tag-0x04 region containing it -- through the shared event queue,
   which the next jg_scene_tick drains (JUNGLE.EXE FUN_1008_2b04 -> ea92).
   Button up only clears capture; drags are not modelled. Returns the number
   of events posted. */
size_t       jg_scene_mouse_button(jg_scene *s, int16_t x, int16_t y,
                                  uint8_t button, bool down);

/* Scene-link table (tag 0x4E). The running scripts call res32 with a 1-based
   index; res32 stores it in v139B and executes the record, whose 22-byte
   entries name the other containers ("jungXXXX.bin"). The port parses the
   table and records the request -- the *switch* itself (open the named
   container, carry the mixer/palette over, re-run its main script) is the
   remaining B3 work. Shipped JUNGMAIN order: burp, bugd, hipp, pinb, shot. */
#define JG_SCENE_LINK_MAX 8
size_t       jg_scene_link_count(const jg_scene *s);
const char  *jg_scene_link_name(const jg_scene *s, size_t index);
/* The scene the scripts asked for (jg_scene_link_name(request-1)), or NULL. */
const char  *jg_scene_pending_scene(const jg_scene *s);

/* The container this scene was opened from ("" when unknown). */
const char  *jg_scene_path(const jg_scene *s);

/* Copy the pending request into OUT and clear it (one switch per request).
   False when nothing is pending. */
bool         jg_scene_take_link(jg_scene *s, char *out, size_t cap);

/* Perform the scripts' scene request: resolve the name against the current
   container's directory, open it, attach the converted asset set from
   `assets_dir` when given (it must belong to the NEW container), re-apply the
   viewport, run its main script and focus it, then close the old scene.
   Returns the new scene, which the caller must use from then on; NULL when
   nothing was pending or the new container failed to open -- in that case the
   old scene is untouched (the request is consumed either way). */
jg_scene    *jg_scene_follow_link(jg_scene *s, const char *assets_dir,
                                 jg_error *e);

/* Topmost live object under a screen point (JUNGS01 S_029, the same walk
   builtin 111's hover tracking uses), or 0. The point is in screen
   coordinates, i.e. after the viewport offset. */
uint16_t     jg_scene_hit_object(jg_scene *s, int32_t x, int32_t y);

/* World->screen origin for the centred 7L world: world (0,0) maps to screen
   ((w-1)/2, (h-1)/2). Call it **before jg_scene_run_main**: the tag-0x04 click
   regions are recorded in world coordinates and are shifted into screen space
   when they register, so a later call would leave them offset. Verified against the original: with a 640x480 frame the
   JUNGMAIN menu's sign sprites match the captured frame pixel-for-pixel at
   (319,239), and a 640x480 hot-(0,0) backdrop placed at world (0,0) lands
   exactly on screen row/column 0. Pass the render target's size; call it
   before rendering and before dispatching mouse coordinates. Defaults to
   (0,0), which keeps synthetic tests in plain screen space. */
void         jg_scene_set_viewport(jg_scene *s, int w, int h);

#endif
