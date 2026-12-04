# Oracle time base: can the reference frame's age be pinned?

> Produced by a read-only research pass on 2026-12-04 (no shell, so the
> emulator was never queried and web search was unavailable). Status notes
> added when the parent installed it: two of its statements have since been
> superseded -- behaviour kind 21 is now implemented (`248af4e`) and the
> tag-0x1E queue is ported, so the "kinds 19/20/21 inert / events dropped"
> sentence in the Go/no-go section is stale; the *conclusion* (the scripted
> timeline still does not run, because nothing starts res551) stands. The
> emulator-probe next steps are still open and are the cheapest way to make
> the age measurable.
>
> **Empirical blocker found 2026-12-04 while trying to instrument the live
> game.** The reference capture (17:37) booted Windows with the S3 Trio64V
> driver: the engine log shows `VESA 640x480 256-colour graphics mode 101h`
> immediately after "Starting Microsoft Windows". A warm Windows restart
> inside the same DOSBox instance (`Exit Windows`, then `win
> c:\jungle\jungle.exe`) came up with `SVGA 800x600 16-colour mode 6Ah`
> (Super VGA driver), and the game refuses to start: "This program requires
> 256 colors or more to run." SYSTEM.INI still names `display.drv=s3trio.drv`
> and the VxD is present, so the fallback is a boot-time condition, not a
> config edit. Any future capture session must confirm `screen_info` reports
> VESA mode 0x101 (640x480, 256-colour) before launching the game -- if it
> says mode 0x6A/800x600x16, restart the emulator instance rather than
> restarting Windows in place.

# Research: pinning the reference frame's simulated age (oracle timebase)

Read-only session: no shell was available, so the **emulator was never queried** (`curl` impossible), and web search failed (provider 402). Everything below is from repo sources + artefact files; unverified items are marked.

## Summary
The capture carries **no timing metadata** — `.info.json` only describes frame geometry — so the existing menu capture's age is unrecoverable and "100 ticks" in `oracle.md` is a sweep point, not a measurement. The clock that decides animation phase is `timeGetTime()` (per-object due-times), not the VGA retrace, and `jg_scene_animate` advances **at most one frame per call per timer**, so age must be fed as many small steps, never one big jump. A fresh capture at a known age is possible by capturing the **first frame whose signature matches the menu**, then pinning the phase with a tick sweep over a small window — but tight pinning is not yet viable as a gate, because the menu's scripted timeline does not run.

## Findings

1. **Timing metadata today: none.** `.info.json` is purely descriptive: `width/height/pitch/pixel_format` = `640/480/2560/BGRX32_ByteArray`, plus `video_mode {bios_mode_number 257, graphics_standard VESA, color_depth "256-colour", width 640, height 480, is_graphics_mode true, is_double_scanned false}`. No timestamp, no frame counter, no emulated-time field. The companion `.text.json` is `{is_text_mode: false, text: ""}` — so **screen-text detection of "menu is up" is impossible on this path**. **Sources:** `/tmp/winbox/JUNGMAIN_menu.info.json`, `/tmp/winbox/JUNGMAIN_menu.text.json`. **Support:** direct evidence. **Confidence:** high.
   The capture itself was hand-made (`curl` after GUI navigation, `findings/oracle.md` "Reproducing"), so wall-clock age is unknown *and* unrecorded — the automation records neither wall clock nor frame counts in the artefacts.

2. **The game's animation clock is `timeGetTime()`, not the retrace.** `S_036`/`S_041` compute object due-times as `timeGetTime + interval` (`findings/sprite_object_struct.md`: "S_036 sets +0x20/+0x22 then computes BOTH due-times from timeGetTime + interval"). **Sources:** `findings/sprite_object_struct.md`. **Support:** direct evidence (decompiled JUNGS01 exports). **Confidence:** high for "timeGetTime"; medium for the quantum (finding 3a).

3. **Two independent clocks decide the phase.**
   (a) *sampled* clock: whatever quantum `timeGetTime` has under Win 3.1 in this DOSBox build — expected ≈ 54.925 ms (PIT IRQ-0, 18.2065 Hz) absent a high-resolution timer driver. **Support:** researcher inference (Win 3.1 `timeGetTime` is PIT-derived); **unverified**, no source available this session. **Confidence:** medium.
   (b) *call rate*: per-frame passes per second (retrace/present-bound). It matters because `jg_scene_animate` fires each timer **at most once per call** — every branch in `engine/src/script/scene.c` (~L556-668) is `if (due && now-due >= 0) { due += interval; frame++; }`, with no catch-up loop (comments record this as the port of `FUN_1000_1868`, `0x35cc`, `0x3f34`). `engine/include/jungle/scene.h` describes it as "timer-driven frame advance". **Support:** direct evidence. **Confidence:** high.
   *Inference:* if any object interval `< tick_ms`, the harness silently drops animation frames; step size must stay below the smallest interval. If all intervals ≫ tick_ms, state is a function of the timestamp value only, with ≤ `tick_ms` fire-late error.

4. **Age of the captured menu frame: unknown and unrecoverable from the artefacts.** Bounds only — it postdates the manual launch (`win`, File > Run, ~80 s intro per `oracle.md`) by an unrecorded interval, and "settles at 94.2% at 100 ticks" is a search point (100 × 16 ms = 1.6 s), not a measurement. **Support:** interpretation of `findings/oracle.md` + `findings/scene_viewport.md` §6. **Confidence:** high (that it is unknown). To *measure* rather than guess: (i) probe the API for an emulated-time/frame-counter field (the gap in finding 1); (ii) burst capture + engine tick sweep (Next steps 2-3); (iii) read the animated objects' own frame index out of the capture by template-matching their type-15 frame list (the `frame % count` → type-1 uid walk in `resolve_sprite`), which yields the counter value directly rather than the time.

5. **Fresh capture at a KNOWN age.** Do not "wait N seconds after the menu appears" — the appearance instant is itself the undefined quantity. Capture the **first** frame whose signature holds; that bounds age to the poll interval Δ.
   ```
   # 0) token read, never echoed
   export TOK=$(cat /tmp/winbox/jungle/api_token)
   API=http://127.0.0.1:8387/api/v1; H='X-Client: mcp'
   mkdir -p /tmp/oracle_timebase
   # 1) reset + scripted launch (not timed: we timestamp the capture)
   curl -s -H "Authorization: Bearer $TOK" -H "$H" $API/dosbox/reset
   curl -s -H "Authorization: Bearer $TOK" -H "$H" -H 'Content-Type: application/json' \
        -d '{"text":"win c:\\jungle\\jungle.exe\r","delay_ms":3000}' $API/input/type
   # 2) poll at 2 Hz until the menu signature holds twice in a row
   python3 tools/oracle_menu_watch.py --url $API --out /tmp/oracle_timebase
   ```
   Detector, deterministic and phase-independent, two framebuffer conditions:
   - **static page agreement ≥ 0.85** against JUNGMAIN's own 640x480 tag-0x06 page (res70, uid 0x158B) expanded with the proven rule — measured 87.85% for that page alone (`scene_viewport.md` §4). Reuse `tools/render7l.read_container` + `compare_frames.expand6`, dropping the 15-byte raw header (`struct.unpack('<IIIHB')`).
   - **animation gate**: two frames 300 ms apart must agree on ≥ 95% of pixels (the intro animates nearly everything; the settled menu is ~94% static apart from the moving sprites).
   Record per capture: `time.time()` of the request, the previous poll's time, and SHA-256 of the raw body — the sidecar metadata `.info.json` lacks.

6. **Which `--ticks`.** The engine's `t = 0` is the state right after `jg_scene_run_main` + `jg_scene_focus` (`dump_frame.c` calls those, then `now = (i+1)*tick_ms`), i.e. the menu's scene start — so the tick count expresses *age since scene start*, not since capture.
   - First-hit captures: age ∈ [0, Δ_poll] (Δ ≈ 500 ms at 2 Hz) → expect `--ticks 0..31` at the default `--tick-ms 16`; confirm by sweep.
   - Absolute age T ms since scene start: `--ticks $T --tick-ms 1` (T calls, 1 ms resolution, <1 ms fire-late error), or `--ticks $((T/16)) --tick-ms 16` (≈63 ticks per simulated second). E.g. 1.6 s → 100 ticks @16 ms; 5 s → 313 @16 ms or 5000 @1 ms.
   - **Trap:** never `--ticks 1 --tick-ms T` — the one-frame-per-call cap makes that advance exactly one frame per timer instead of ⌊T/interval⌋.

7. **Go/no-go.** *No-go* for gating one frame at a tight `--min-match`; *go* for structural gates now, realistic tolerance **±1 animation frame per object** (≈ ±55 ms `timeGetTime` quantisation, plus ≤ `tick_ms` fire-late). The residual 5.8% is the menu's *scripted* timeline (kinds 19/20/21 inert, tag-0x1E events dropped — `scene_viewport.md` §7), so matching phase by tick count is currently luck, not reproduction. Suggested gate today: `--min-coverage 0.98 --min-match 0.90` (4 pp headroom under the observed 94.2% best) plus an explicit exclusion list for animated tiles; tighten to ≥ 0.93 only after the timeline runs. **Support:** interpretation. **Confidence:** medium-high.

## Contradictions
- `scene_viewport.md` §3 tabulates "+100 ticks (1.6 s of animations)" as a real improvement, while §7 says the scripted timers `res15/16/12/142` never fire and the timeline is "mapped, not yet executed". Reconcile by reading the 1.6 s gain as coming from **object-level** due-times armed at construction (types 1/5/9), not from tag-0x13 timers — that reconciliation is interpretive, not source-stated.
- `oracle.md` says the intro is "~80 s"; no artefact confirms the emulated duration, so it cannot be used as a clock check.

## Missing evidence
- **Emulator API never probed** (no shell this session). Unverified: whether `/api/v1/status` or `/api/v1/dosbox/info` exposes an emulated time or frame counter; whether `/api/v1/input/type`'s `delay_ms` counts wall or emulated time; whether `/api/v1/script/*` can hold the VM at a frame stamp.
- `timeGetTime` granularity under `dosbox-automation` 0.85.1 + Win 3.1: assumed 54.925 ms, unverified.
- The actual intervals of JUNGMAIN's animated objects (decides whether 16 ms steps drop frames).
- Pixel cost of one animation-frame step on the score (needed for the real tolerance instead of the assumed ±1 frame).
- `tools/oracle_menu_watch.py` does not exist; step 5 assumes it is written (≈60 lines: poll `/video/frame`, strip header, recover indices, test both conditions).

## Sources
- Kept: `findings/oracle.md` — capture recipe, endpoints, 100-tick row.
- Kept: `findings/scene_viewport.md` §4-§8 — page-art 87.85%, timeline status, residuals.
- Kept: `findings/sprite_object_struct.md` — `S_036`/`S_041` use `timeGetTime`; one-fire-per-call bodies; kinds 19/20/21 semantics.
- Kept: `engine/src/script/scene.c` (`jg_scene_animate`) — one-fire-per-call `due += interval` accumulator.
- Kept: `engine/src/main.c`, `engine/tools/dump_frame.c` — `plat_ticks_ms()` in the player; `now = (i+1)*tick_ms` in the harness.
- Kept: `tools/compare_frames.py`, `/tmp/winbox/JUNGMAIN_menu.{info,text}.json`.
- Rejected: web search — provider returned 402; no external grounding obtained.

## Next steps
1. Probe `$API/status`, `$API/dosbox/info`, `$API/video/frame/info` for a time/frame-counter field; if present, Q2 becomes measurable outright.
2. Burst-capture 40 frames at 20 Hz at the menu; per-pixel variance gives the animated-tile mask (feeds the detector and the gate exclusion list).
3. Sweep `--ticks 0..400 --tick-ms 1` against one capture and plot score vs tick: a sharp unique peak means the phase is pinnable; a flat plateau means only a coverage gate is honest.
