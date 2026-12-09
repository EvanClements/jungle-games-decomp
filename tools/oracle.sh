#!/bin/sh
# Reproducible reference oracle: Windows 3.1 + the S3 256-colour driver + the
# shipped game, headless under dosbox-automation, driven over its REST API.
#
#   tools/oracle.sh prep        extract the floppies, merge the install source,
#                               copy the game, write the instance config
#   tools/oracle.sh install     unattended Windows 3.1 setup into the C: image
#   tools/oracle.sh driver      install the S3 driver disk (needs $ORACLE_DRIVER)
#   tools/oracle.sh snapshot    archive C: so a later spin is a restore
#   tools/oracle.sh run         boot Windows and the game, wait for the menu
#                               (title screen first, then the palette gate)
#   tools/oracle.sh capture     save reference frames (+ raw, info, text)
#   tools/oracle.sh verify      check 640x480x256 and diff the engine against it
#   tools/oracle.sh pointer X Y [--click] [--blind] [--capture F]
#                               put the guest's pointer on a screen point (via
#                               tools/oracle_mouse.py); --blind once the game
#                               owns the pointer and hides the cursor
#   tools/oracle.sh snd         install the Windows 3.1 Sound Blaster wave driver
#                               (SNDBLST.DR_ from the media) + SYSTEM.INI section
#   tools/oracle.sh smoke       prove the engine draws 640x480x256 (no Windows)
#   tools/oracle.sh all         prep, restore-or-install, svga-or-driver, run,
#                               capture, verify, snapshot
#   tools/oracle.sh doctor      report what is present and what is missing
#
# Everything it creates lives outside the repository ($ORACLE_DIR), because
# Windows 3.1 and the game data are copyrighted: the repo keeps the recipe,
# this script and the measured numbers, never the bytes. The engine only ever
# reads originals the user supplies.
#
# Environment:
#   JUNGLE_DATA    directory holding the shipped .BIN/.DLL/.EXE (default: the
#                  parent of the repo, i.e. ~/Games/Jungle for this checkout)
#   ORACLE_DIR     state directory (default: ~/.cache/jungle-oracle)
#   ORACLE_ZIP     Windows 3.1 media zip (default: $JUNGLE_DATA/Windows 3.1.zip)
#   ORACLE_DRIVER  S3 Trio64V+ Win 3.1 driver: a directory or a zip
#   ORACLE_PORT    REST port (default 8387; the MCP bridge owns 8386)
#   DOSBOX_BIN     engine binary (default: the dosbox-automation install)
#
# The driver is the one item this script cannot fetch: the S3 "DOSBOX-Win 3xx
# s3drivers" archive is third-party content. Drop it in ORACLE_DRIVER once (or
# install it by hand inside Windows) and `snapshot` after; every later spin is
# a restore and needs nothing external.
#
# Requires: curl, python3, mtools (mcopy) for the floppy images, tar+gzip.

set -eu

REPO=$(cd "$(dirname "$0")/.." && pwd)
: "${JUNGLE_DATA:=$(cd "$REPO/.." && pwd)}"
: "${ORACLE_DIR:=$HOME/.cache/jungle-oracle}"
: "${ORACLE_ZIP:=$JUNGLE_DATA/Windows 3.1.zip}"
: "${ORACLE_PORT:=8387}"
: "${DOSBOX_BIN:=$HOME/.local/opt/dosbox-automation/bin/dosbox}"
: "${ORACLE_SVGA:=$ORACLE_DIR/wfw311/files}"
# Which emulated SVGA chip the guest sees. It is not cosmetic: the S3 driver
# needs svga_s3 (it programs the Trio64), while the generic WfW driver has no S3
# support at all and sets a legacy vendor mode instead (0x2E = ET4000
# 640x480x256), so it needs svga_et4000. `driver` and `svga` each pin the right
# one; ORACLE_MACHINE overrides for an experiment.
: "${ORACLE_MACHINE:=svga_s3}"

C=$ORACLE_DIR/c            # the emulated C: drive (one directory)
SRC=$ORACLE_DIR/w31src     # merged Windows 3.1 install source (C:\W31)
FLOP=$ORACLE_DIR/floppies  # the six Win 3.1 disks, extracted
REFS=$ORACLE_DIR/refs      # captured reference frames
CONF=$ORACLE_DIR/oracle.conf
TOKEN_FILE=$ORACLE_DIR/api_token
PIDFILE=$ORACLE_DIR/dosbox.pid
LOGFILE=$ORACLE_DIR/dosbox.log
SNAP=$ORACLE_DIR/c-drive.tar.gz
API="http://127.0.0.1:$ORACLE_PORT/api/v1"

say()  { printf '%s\n' "$*"; }
step() { printf '\n== %s\n' "$*"; }
warn() { printf 'warning: %s\n' "$*" >&2; }
die()  { printf 'error: %s\n' "$*" >&2; exit 1; }
need() { command -v "$1" >/dev/null 2>&1 || die "missing dependency: $1"; }

# api METHOD PATH [JSON]. stdin is closed for curl: callers loop over a pipe of
# commands and curl must not swallow the next line (send() would type nothing).
api() {   # api METHOD PATH [JSON]
    _m=$1; _p=$2
    if [ $# -ge 3 ]; then
        curl -sS -m 20 -X "$_m" -H "Authorization: Bearer $(cat "$TOKEN_FILE")" \
             -H 'X-Client: oracle' -H 'Content-Type: application/json' \
             --data "$3" "$API/$_p" </dev/null
    else
        curl -sS -m 20 -X "$_m" -H "Authorization: Bearer $(cat "$TOKEN_FILE")" \
             -H 'X-Client: oracle' "$API/$_p" </dev/null
    fi
}

json_str() { python3 -c 'import json,sys;print(json.dumps(sys.stdin.read()))' <<EOF
$1
EOF
}

api_up() { curl -sS -m 2 -o /dev/null -H "Authorization: Bearer $(cat "$TOKEN_FILE" 2>/dev/null || echo x)" "$API/status" 2>/dev/null; }

wait_api() {   # wait_api SECONDS
    _n=0
    while [ "$_n" -lt "$1" ]; do
        if api_up; then return 0; fi
        sleep 1; _n=$((_n + 1))
    done
    return 1
}

screen() { api GET video/text | python3 -c 'import json,sys;print(json.load(sys.stdin)["text"])'; }

# type_text TEXT: literal characters (no escape processing). The engine also
# refuses input while a sequence replay drains, so retry until it takes it.
type_text() {
    _body=$(python3 -c 'import json,sys;print(json.dumps({"text":sys.argv[1]}))' "$1")
    _n=0
    while [ "$_n" -lt 40 ]; do
        _r=$(api POST input/type "$_body" 2>/dev/null || true)
        case "$_r" in
            *'"chars"'*) return 0 ;;
        esac
        sleep 0.25 2>/dev/null || sleep 1
        _n=$((_n + 1))
    done
    warn "keystrokes never accepted: $1"
    return 1
}

# key NAME: press+release one KBD_* key. The engine admits one replay at a
# time and answers 409 while the previous one drains, so retry.
key() {
    _n=0
    while [ "$_n" -lt 40 ]; do
        _r=$(api POST input/sequence \
             "{\"events\":[{\"type\":\"key\",\"key\":\"$1\",\"pressed\":true,\"delay_ms\":30},{\"type\":\"key\",\"key\":\"$1\",\"pressed\":false,\"delay_ms\":30}]}" 2>/dev/null || true)
        case "$_r" in
            *'"status": "ok"'*) return 0 ;;
        esac
        sleep 0.25 2>/dev/null || sleep 1
        _n=$((_n + 1))
    done
    warn "key $1 never accepted (replay busy?)"
    return 1
}

# send TEXT: type the printable part and press Enter for each \r it contains,
# so a command reads the way it looks ("c:\r" is "c:" then Enter). Other
# backslashes are left alone, which matters for DOS paths ("cd \\w31").
# send TEXT: interpret each \r as "press Enter" and type the text between
# them, so a command reads the way it looks ("c:\r" is "c:" then Enter).
# Other backslashes are left alone, which matters for DOS paths ("cd \\w31").
# python emits one action per line ("t<TAB>text" or "k" for Enter) so the loop
# never has to guess where a segment ends.
send() {
    python3 -c '
import sys
t = sys.argv[1].replace("\\r", "\n")
segs = t.split("\n")
for i, seg in enumerate(segs):
    if seg:
        print("t\t" + seg)
    if i < len(segs) - 1:
        print("k")
' "$1" | while IFS="$(printf '\t')" read -r _op _arg; do
        case "$_op" in
            t) type_text "$_arg" ;;
            k) key KBD_enter ;;
        esac
    done
}

wait_screen() {   # wait_screen SECONDS REGEX  -> prints the matching screen
    _n=0
    while [ "$_n" -lt "$1" ]; do
        _s=$(screen 2>/dev/null || true)
        if printf '%s' "$_s" | grep -qiE "$2"; then
            printf '%s\n' "$_s"; return 0
        fi
        sleep 2; _n=$((_n + 2))
    done
    return 1
}

# --- prep ----------------------------------------------------------------

prep() {
    need python3; need curl; need mcopy; need unzip; need tar
    mkdir -p "$ORACLE_DIR" "$C" "$REFS"

    if [ ! -x "$DOSBOX_BIN" ]; then
        die "DOSBox binary not found at $DOSBOX_BIN (set DOSBOX_BIN). See findings/oracle.md for the dosbox-automation install."
    fi

    step "Windows 3.1 media"
    if [ ! -f "$FLOP/Disk01.img" ]; then
        [ -f "$ORACLE_ZIP" ] || die "Windows 3.1 media zip not found at $ORACLE_ZIP (set ORACLE_ZIP)."
        rm -rf "$ORACLE_DIR/_x"; mkdir -p "$ORACLE_DIR/_x"
        unzip -q -o "$ORACLE_ZIP" -d "$ORACLE_DIR/_x"
        mkdir -p "$FLOP"
        _d=$(dirname "$(find "$ORACLE_DIR/_x" -name 'Disk01.img' | head -1)")
        [ -n "$_d" ] || die "no Disk01.img inside $ORACLE_ZIP"
        cp "$_d"/*.img "$FLOP"/
        rm -rf "$ORACLE_DIR/_x"
        say "extracted media to $FLOP"
    else
        say "media already extracted in $FLOP"
    fi

    step "merged install source (C:\\W31)"
    if [ ! -f "$SRC/SETUP.EXE" ]; then
        rm -rf "$SRC"; mkdir -p "$SRC"
        for i in 01 02 03 04 05 06; do
            [ -f "$FLOP/Disk$i.img" ] || die "missing $FLOP/Disk$i.img"
            mcopy -s -m -o -i "$FLOP/Disk$i.img" "::*" "$SRC"/ 2>/dev/null
        done
        say "merged 6 disks into $SRC ($(du -sh "$SRC" | cut -f1))"
    else
        say "install source already merged in $SRC"
    fi
    # C:\W31 is the /S: source Windows Setup copies from.
    rm -rf "$C/W31"; cp -a "$SRC" "$C/W31"

    step "game files (from JUNGLE_DATA)"
    [ -d "$JUNGLE_DATA" ] || die "JUNGLE_DATA ($JUNGLE_DATA) is not a directory"
    [ -f "$JUNGLE_DATA/JUNGLE.EXE" ] || die "$JUNGLE_DATA/JUNGLE.EXE not found"
    mkdir -p "$C/JUNGLE"
    cp "$JUNGLE_DATA/JUNGLE.EXE" "$JUNGLE_DATA"/*.DLL "$JUNGLE_DATA"/*.BIN "$C/JUNGLE"/
    say "copied $(ls "$C/JUNGLE" | wc -l) game files into $C/JUNGLE"

    step "answer file"
    # SETUP.SHH is the shipped automated-setup profile; turn off the review
    # screen and drop the network client so Setup runs end to end.
    sed -e 's/^showsysinfo *= *yes/showsysinfo=no/' \
        -e 's/^network *=.*/network=/' \
        "$SRC/SETUP.SHH" > "$C/W31/SETUPJ.SHH"

    step "instance config"
    [ -f "$TOKEN_FILE" ] || (head -c 32 /dev/urandom | od -An -tx1 | tr -d ' \n' > "$TOKEN_FILE"; chmod 600 "$TOKEN_FILE")
    cat > "$CONF" <<EOF
# Generated by tools/oracle.sh -- edit the script, not this file.
[dosbox]
machine = ${ORACLE_MACHINE:-svga_s3}
memsize = 16
[webserver]
webserver_enabled = true
webserver_port = $ORACLE_PORT
webserver_token_file = false
[cpu]
core = auto
cycles = auto
[autoexec]
mount C "$C"
SET PATH=C:\\WINDOWS;C:\\DOS
C:
EOF
    if [ -n "${ORACLE_DRIVER:-}" ]; then
        rm -rf "$C/S3DRV"; mkdir -p "$C/S3DRV"
        if [ -d "$ORACLE_DRIVER" ]; then
            cp -a "$ORACLE_DRIVER"/. "$C/S3DRV"/
        elif mdir -i "$ORACLE_DRIVER" :: >/dev/null 2>&1; then
            # A 1.44 MB OEM floppy image (the S3 "BRAVO VGA" disk layout: the
            # Win 3.1 drivers live under ::/WIN31, Win 95 under ::/WIN95).
            if mdir -i "$ORACLE_DRIVER" ::/WIN31 >/dev/null 2>&1; then
                mcopy -s -m -o -i "$ORACLE_DRIVER" "::/WIN31/*" "$C/S3DRV"/ 2>/dev/null
            else
                mcopy -s -m -o -i "$ORACLE_DRIVER" "::/*" "$C/S3DRV"/ 2>/dev/null
            fi
        elif [ -f "$ORACLE_DRIVER" ]; then
            unzip -q -o "$ORACLE_DRIVER" -d "$C/S3DRV"
        else
            warn "ORACLE_DRIVER set but not a directory, zip or floppy image: $ORACLE_DRIVER"
        fi
    fi
    say "wrote $CONF"
}

# --- instance ------------------------------------------------------------

running() { [ -f "$PIDFILE" ] && kill -0 "$(cat "$PIDFILE")" 2>/dev/null; }

# Every instance started from *our* config, whether or not the pidfile is
# current (a stale pidfile used to leave an old instance holding the port).
our_pids() { pgrep -f "^$DOSBOX_BIN --conf $CONF" 2>/dev/null || true; }

start() {
    [ -f "$CONF" ] || die "no config yet: run 'tools/oracle.sh prep'"
    if running; then say "already running (pid $(cat "$PIDFILE"))"; return 0; fi
    if _p=$(our_pids) && [ -n "$_p" ]; then
        # An instance from this config is up but the pidfile points elsewhere:
        # adopt it rather than starting a second one that cannot bind the port.
        _first=$(printf '%s\n' "$_p" | head -1)
        if api_up; then
            echo "$_first" > "$PIDFILE"
            say "adopted running instance (pid $_first, $API)"
            return 0
        fi
    fi
    export DOSBOX_API_TOKEN=$(cat "$TOKEN_FILE")
    # Dummy video driver: the frame the API serves is the adapter's own, so
    # nothing is lost by not opening a window.
    SDL_VIDEODRIVER=dummy "$DOSBOX_BIN" --conf "$CONF" --noprimaryconf --nolocalconf \
        >>"$LOGFILE" 2>&1 &
    echo $! > "$PIDFILE"
    if ! wait_api 20; then
        warn "instance did not answer on port $ORACLE_PORT; tail of $LOGFILE:"
        tail -20 "$LOGFILE" >&2 || true
        return 1
    fi
    say "instance up (pid $(cat "$PIDFILE"), $API)"
}

stop() {
    api POST dosbox/shutdown '{}' >/dev/null 2>&1 || true
    _n=0
    while [ -n "$(our_pids)" ] && [ "$_n" -lt 10 ]; do sleep 1; _n=$((_n + 1)); done
    for _p in $(our_pids); do kill "$_p" 2>/dev/null || true; done
    sleep 1
    for _p in $(our_pids); do kill -9 "$_p" 2>/dev/null || true; done
    rm -f "$PIDFILE"
    if [ -n "$(our_pids)" ]; then warn "instances still alive"; return 1; fi
    say "stopped"
}

# The S3 display driver writes `[386Enh] display=*vdds3764` the first time it
# runs, but VDDS3764.386's *internal* VxD name is VDDVGA (checked with
# `strings`), so WIN386 can never resolve that name and the next boot dies with
# "Cannot find a device file ... vdds3764". The built-in `*vddvga` is the VDD
# that actually works. Must run offline: the guest rewrites SYSTEM.INI at boot
# and at shutdown.
fix_vdd() {
    _ini="$C/WINDOWS/SYSTEM.INI"
    [ -f "$_ini" ] || return 0
    if grep -qiE "^[[:space:]]*display=[[:space:]]*\*vdds3764" "$_ini"; then
        if [ -n "$(our_pids)" ] || running; then
            warn "cannot fix the VDD line with the guest running"
            return 1
        fi
        python3 "$REPO/tools/ini_set.py" "$_ini" 386Enh display '*vddvga'
        say "  rewrote [386Enh] display=*vdds3764 -> *vddvga (S3 VDD is named VDDVGA internally)"
    fi
}

# --- install -------------------------------------------------------------

# The Windows 3.1 batch setup is text-mode and asks a handful of questions even
# with an answer file. This drives it: each rule is (screen regex, keys). The
# keys are sent as a line unless the rule starts with '!' (sent raw).
LOCK=$ORACLE_DIR/lock

# Two drivers typing into one guest is chaos, so install/driver/all take a
# lock. A stale one (a killed run) is reported, not silently stolen.
take_lock() {
    if ! mkdir "$LOCK" 2>/dev/null; then
        if [ "$(cat "$LOCK/pid" 2>/dev/null || echo)" = "$$" ]; then
            return 0                      # re-entrant (all -> install)
        fi
        if [ ! -f "$LOCK/pid" ] || ! kill -0 "$(cat "$LOCK/pid" 2>/dev/null || echo 0)" 2>/dev/null; then
            warn "removing a stale lock ($(cat "$LOCK/pid" 2>/dev/null || echo 'no pid'))"
            rm -rf "$LOCK"
        else
            die "another oracle.sh run holds $LOCK (pid $(cat "$LOCK/pid" 2>/dev/null || echo '?')); remove it if that is wrong"
        fi
    fi
    echo $$ > "$LOCK/pid"
    trap 'rm -rf "$LOCK"' EXIT INT TERM
}

install() {
    take_lock
    start
    step "Windows 3.1 setup"
    if [ -f "$C/WINDOWS/WIN.COM" ]; then
        say "C:\\WINDOWS already installed; nothing to do (use 'driver' next)"
        return 0
    fi
    send "c:\r"; sleep 1
    send "\r"
    send "cd \\w31\r"; sleep 1
    send "setup /H:SETUPJ.SHH /S:C:\\W31\r"

    _n=0
    while [ "$_n" -lt ${ORACLE_INSTALL_TIMEOUT:-1800} ]; do
        _s=$(screen 2>/dev/null || true)
        # Setup's prompts, in the order the text-mode installer asks them.
        case "$_s" in
            *"Continue"*|*"ENTER to continue"*|*"Press ENTER"*|*"press ENTER"*)
                send "\r" ;;
            *"Insert"*"disk"*|*"insert"*"disk"*)
                send "\r" ;;
            *"Do you want to"*)
                send "n\r" ;;
        esac
        if [ -f "$C/WINDOWS/WIN.COM" ]; then
            _g=$(api GET video/frame/info 2>/dev/null | python3 -c 'import json,sys
try: print(json.load(sys.stdin)["video_mode"]["is_graphics_mode"])
except Exception: print("False")' 2>/dev/null || true)
            if [ "$_g" = "True" ]; then
                say "setup finished (WIN.COM present, Windows is in graphics mode)"
                firstrun
                return 0
            fi
        fi
        sleep 3; _n=$((_n + 3))
        [ $((_n % 30)) -eq 0 ] && say "  ... installing (${_n}s)"
    done
    warn "setup did not finish within ${ORACLE_INSTALL_TIMEOUT:-1800}s"
    return 1
}

# Windows 3.1's first boot asks about the tutorial; the dialog is modal and
# would swallow the game launch. Escape closes it on the installs seen here;
# the snapshot taken afterwards keeps later spins clean.
firstrun() {
    step "dismissing the first-boot tutorial prompt"
    key KBD_esc || true
    sleep 2
    key KBD_esc || true
    sleep 2
}

# reset: drop the installed Windows (keeping the media and the game) so
# 'install' can run from scratch.
reset() {
    stop
    step "reset"
    rm -rf "$C/WINDOWS" "$C/DOS" "$C/AUTOEXEC.BAT" "$C/CONFIG.SYS" 2>/dev/null || true
    rm -rf "$C/W31"; cp -a "$SRC" "$C/W31"
    [ -f "$C/W31/SETUPJ.SHH" ] || sed -e 's/^showsysinfo *= *yes/showsysinfo=no/' \
        -e 's/^network *=.*/network=/' "$SRC/SETUP.SHH" > "$C/W31/SETUPJ.SHH"
    say "C: reset to the install source (game files kept)"
}

# The S3 driver: Windows Setup (from Program Manager) with an OEM disk. The
# keystrokes are only reached when ORACLE_DRIVER was supplied at prep time;
# doing it by hand once and snapshotting is equally valid.
# SYSTEM.INI is only safe to edit with the guest down (see driver()), and both
# driver installers need the same "stop, then insist it is really gone" dance.
stop_offline() {   # stop_offline WHAT
    if running || [ -n "$(our_pids)" ]; then
        stop >/dev/null 2>&1 || true
        _n=0
        while [ -n "$(our_pids)" ] && [ "$_n" -lt 15 ]; do sleep 1; _n=$((_n + 1)); done
        [ -z "$(our_pids)" ] || {
            warn "$1: guest still running; refusing to edit SYSTEM.INI"
            return 1
        }
    fi
    return 0
}

set_machine() {   # set_machine svga_s3 | svga_et4000
    [ -f "$CONF" ] || return 0
    if grep -qE "^machine[[:space:]]*=" "$CONF"; then
        sed -i "s/^machine[[:space:]]*=.*/machine = $1/" "$CONF"
    else
        sed -i "s/^\[dosbox\]$/[dosbox]\nmachine = $1/" "$CONF"
    fi
    say "  machine = $1"
}

driver() {
    take_lock
    # Offline only: the guest rewrites SYSTEM.INI at boot and at shutdown, so
    # editing it with Windows running (or booting) can lose whole sections --
    # that is how the [386Enh] device= block once vanished and WIN386 then
    # reported "cannot find a device file" / "invalid VxD dynamic link call".    step "S3 256-colour driver (OEMSETUP.INF profile D0608)"
    stop_offline "S3" || return 1
    set_machine svga_s3     # S3TRIO.DRV programs the Trio64
    fix_vdd
    if [ ! -d "$C/S3DRV" ] || [ -z "$(ls -A "$C/S3DRV" 2>/dev/null)" ]; then
        warn "no driver disk staged: set ORACLE_DRIVER (dir / zip / 1.44 MB OEM image)"
        warn "and re-run 'prep'. The S3 'BRAVO VGA' disk used here keeps the"
        warn "Win 3.1 side under ::/WIN31 with OEMSETUP.INF + S3TRIO.DRV."
        return 1
    fi
    if grep -qi "s3trio" "$C/WINDOWS/SYSTEM.INI" 2>/dev/null; then
        say "SYSTEM.INI already selects s3trio.drv; nothing to do"
        return 0
    fi
    [ -f "$C/S3DRV/S3TRIO.DRV" ] || { warn "S3TRIO.DRV missing from $C/S3DRV"; return 1; }
    [ -f "$C/S3DRV/OEMSETUP.INF" ] || warn "OEMSETUP.INF missing; installing the known D0608 file set"

    step "files"
    for f in S3TRIO.DRV VGACOLOR.2GR VGALOGO.LGO VGALOGO.RLE VDDS3764.386 \
             S3911GRB.3GR RFMK2V.INI 8811_SWC.INI RFMK2V.DLL RFMDCI.DRV; do
        if [ -f "$C/S3DRV/$f" ]; then
            cp "$C/S3DRV/$f" "$C/WINDOWS/SYSTEM/$f"
            say "  SYSTEM/$f"
        else
            warn "  $f not on the disk"
        fi
    done

    step "SYSTEM.INI"
    cp -n "$C/WINDOWS/SYSTEM.INI" "$ORACLE_DIR/SYSTEM.INI.vga" 2>/dev/null || true
    # OEMSETUP.INF profile D0608 ("S3 Trio64V 1.64.06 640x480 256 col"):
    #   the [display] line  -> display.drv=s3trio.drv, 386grabber=vgacolor.2gr,
    #                          vdd=vdds3764.386, logo=vgalogo.lgo/rle,
    #                          font=s3911grb.3gr;
    #   section [D0608]     -> the [DISPLAY] keys below (color-format=8 is
    #                          256 colours, screen-size=640 is 640 px wide).
    # Win 3.1 keeps display settings in SYSTEM.INI sections [boot],
    # [boot.description], [386Enh] and [display].
    ini="$C/WINDOWS/SYSTEM.INI"
    set_ini() { python3 "$REPO/tools/ini_set.py" "$ini" "$1" "$2" "$3"; }
    set_ini boot              386grabber     vgacolor.2gr
    set_ini boot              display.drv    s3trio.drv
    set_ini boot.description  display.drv    "S3 Trio64V 640x480 256"
    set_ini 386Enh            display        '*vdds3764'
    set_ini display           dac-type       nbt
    set_ini display           polygon-support on
    set_ini display           ellipse-support on
    set_ini display           font-caching   ''
    set_ini display           scache         on
    set_ini display           textrmw        0
    set_ini display           fastmmio       off   # the MMIO blit path spins
    set_ini display           screen-size    640
    set_ini display           color-format   8
    set_ini display           dpi            96
    set_ini display           virtualize-vga ''
    say "  15 keys set from the INF"

    step "verify"
    grep -qiE "^display\.drv=s3trio\.drv" "$C/WINDOWS/SYSTEM.INI" \
        && say "  display.drv=s3trio.drv" || warn "  display.drv not set"
    grep -qiE "^color-format=8" "$C/WINDOWS/SYSTEM.INI" \
        && say "  color-format=8 (256 colours)" || warn "  color-format missing"
    say "boot the guest and check 'oracle.sh run' reaches VESA 0x101"
    warn "known limitation: the S3 driver's extended DAC/accelerator path is"
    warn "not emulated by dosbox-automation 0.85.1, so the screen can stay"
    warn "black while the driver writes port 0xBEE9. Toggle [display]"
    warn "scache/polygon-support/ellipse-support/textrmw, or use another"
    warn "S3TRIO.DRV build, or switch to the generic driver: oracle.sh svga."
    warn "See findings/oracle.md."
}

# The generic 256-colour driver from Windows for Workgroups 3.11. The
# SETUP.INF [display] row `8vga480` is the recipe:
#
#   8vga480 = 1:svga256.drv, "Super VGA (640x480, 256 colors) ",
#             "100,96,96", , 2:vgalogo.lgo, 2:vddsvga.386, 2:vgadib.3gr,
#             , 2:vgalogo.rle, svga640
#
# i.e. driver svga256.drv, VDD vddsvga.386, 386 grabber vgadib.3gr, logo
# vgalogo.lgo/.rle, and the [svga640] work section (resolution=1 plus
# SysVMIn2ndBank=FALSE).
#
# Two details decide whether it works, both found the hard way:
#
#  - `display=vddsvga.386`, NOT `display=*vddsvga`. Like the S3 VDD, the file's
#    LE module name is VDDVGA, so the `*name` form looks for a module called
#    VDDSVGA and WIN386 stops with "Cannot find a device file ... vddsvga"
#    before Windows starts. The filename form loads it and it answers to the
#    name everything else uses (VDDVGA).
#  - it is not a VBE driver. SVGA256.DRV is 1993 vintage: its chipset table is
#    OAK/ATI/WD/Cirrus542x/6420/Trident/Tseng/V7 (no S3, no VESA), and it sets
#    a *legacy vendor BIOS mode* -- on a Tseng-clone board that is 0x2E =
#    640x480x256. Under `machine = svga_s3` the emulator rejects every mode it
#    probes (0x2E/0x53/0x5D/0x5F/0x62) and the driver fails with "An error
#    occured while trying to initialize the video adapter"; under
#    `machine = svga_et4000` the ET4000 wins and mode 0x2E comes up. So the
#    machine choice and the driver choice are one decision.
svga() {
    take_lock
    step "generic Super VGA 640x480x256 driver (WfW 3.11 profile 8vga480)"
    stop_offline "svga" || return 1
    set_machine svga_et4000  # SVGA256.DRV sets the ET4000 0x2E mode
    [ -d "$C/WINDOWS/SYSTEM" ] || { warn "no installed C: (run install first)"; return 1; }
    if [ -z "${ORACLE_SVGA:-}" ] || [ ! -f "$ORACLE_SVGA/SVGA256.DRV" ]; then
        warn "no expanded driver set in $ORACLE_SVGA"
        warn "it needs SVGA256.DRV VDDSVGA.386 VGADIB.3GR VGALOGO.LGO VGALOGO.RLE"
        warn "from WfW 3.11 disks 1-2 (SVGA256.DR_, VDDSVGA.38_, VGADIB.3G_,"
        warn "VGALOGO.LG_, VGALOGO.RL_, all KWAJ-compressed): expand them with"
        warn "  gcc -o /tmp/kwaj_expand tools/kwaj_expand.c -lmspack"
        warn "  /tmp/kwaj_expand SVGA256.DR_ SVGA256.DRV   # and the other four"
        warn "then point ORACLE_SVGA at that directory."
        return 1
    fi

    step "files"
    for f in SVGA256.DRV VDDSVGA.386 VGADIB.3GR VGALOGO.LGO VGALOGO.RLE; do
        if [ -f "$ORACLE_SVGA/$f" ]; then
            cp "$ORACLE_SVGA/$f" "$C/WINDOWS/SYSTEM/$f"
            say "  SYSTEM/$f"
        else
            warn "  $f missing from $ORACLE_SVGA"
            return 1
        fi
    done

    step "SYSTEM.INI"
    cp -n "$C/WINDOWS/SYSTEM.INI" "$ORACLE_DIR/SYSTEM.INI.vga" 2>/dev/null || true
    ini="$C/WINDOWS/SYSTEM.INI"
    set_ini() { python3 "$REPO/tools/ini_set.py" "$ini" "$1" "$2" "$3"; }
    set_ini boot              386grabber     vgadib.3gr
    set_ini boot              display.drv    svga256.drv
    set_ini boot.description  display.drv    "Super VGA (640x480, 256 colors)"
    set_ini 386Enh            display        'vddsvga.386'
    set_ini 386Enh            SysVMIn2ndBank FALSE
    set_ini svga256.drv       resolution     1
    set_ini svga256.drv       svgamode       ''
    set_ini svga256.drv       dpi            ''
    # The S3 keys in [display] are inert under another driver, but a stale
    # fastmmio/scache cannot then be mistaken for this driver's behaviour.
    set_ini display           fastmmio       ''
    set_ini display           scache         ''
    set_ini display           screen-size    ''
    set_ini display           color-format   ''
    say "  11 keys set from the SETUP.INF 8vga480 row + [svga640]"

    step "verify"
    grep -qiE "^display\.drv=svga256\.drv" "$ini" \
        && say "  display.drv=svga256.drv" || { warn "  display.drv not set"; return 1; }
    grep -qiE "^display=vddsvga\.386" "$ini" \
        && say "  [386Enh] display=vddsvga.386" || warn "  VDD line not set"
    grep -qiE "^386grabber=vgadib\.3gr" "$ini" \
        && say "  386grabber=vgadib.3gr" || warn "  grabber line not set"
    say "next: oracle.sh run (cold boot), then capture + verify"
}

# --- sound ---------------------------------------------------------------

# The guest ships MMSYSTEM but no wave device: SYSTEM.INI has
# `sound.drv=mmsound.drv` and `[drivers] timer/midimapper` only, so every
# waveOut call fails and the guest is digitally silent (measured: 18 s of menu
# PCM at -91 dBFS). The Windows 3.1 media carries the fix -- SETUP.INF 1113:
#   soundblaster = 3:sndblst.drv, "Wave,MIDI", "Creative Labs Sound Blaster 1.0"
# -- as the compressed SNDBLST.DR_ (a 14-byte SZDD header, which is why
# tools/mssexpand.py exists: COMPRESS.EXE's documented header is 13).
# Installed, the menu peaks at -16.7 dBFS (mean -39.7) and the capture carries
# the game's mixer output, which is what L2 needs.
snd() {
    take_lock
    step "Sound Blaster wave driver (SETUP.INF 1113, Wave+MIDI)"
    stop_offline "SNDBLST" || return 1
    if [ ! -f "$C/W31/SNDBLST.DR_" ]; then
        warn "no $C/W31/SNDBLST.DR_ (the Windows 3.1 media dir); run 'prep' first,"
        warn "or drop SNDBLST.DR_ there from the Windows 3.1 setup disks"
        return 1
    fi
    step "expand"
    python3 "$REPO/tools/mssexpand.py" "$C/W31/SNDBLST.DR_" \
            "$C/WINDOWS/SYSTEM/SNDBLST.DRV" || return 1
    [ -f "$C/WINDOWS/SYSTEM.INI.nosnd" ] \
        || cp "$C/WINDOWS/SYSTEM.INI" "$C/WINDOWS/SYSTEM.INI.nosnd"
    step "SYSTEM.INI"
    _ini="$C/WINDOWS/SYSTEM.INI"
    set_ini() { python3 "$REPO/tools/ini_set.py" "$_ini" "$1" "$2" "$3"; }
    set_ini drivers      wave       sndblst.drv
    set_ini drivers      midi       sndblst.drv
    set_ini drivers      aux        sndblst.drv
    set_ini sndblst.drv  port       220
    set_ini sndblst.drv  int        7
    set_ini sndblst.drv  dmachannel 1
    step "verify"
    grep -qiE "^wave=sndblst\.drv" "$_ini" \
        && say "  [drivers] wave/midi/aux=sndblst.drv" \
        || { warn "  wave line not set"; return 1; }
    grep -qiE "^port=220" "$_ini" \
        && say "  [sndblst.drv] port=220 int=7 dmachannel=1" \
        || warn "  [sndblst.drv] section not set"
    say "next: oracle.sh run (cold boot: Windows loads the driver), then"
    say "      POST capture/audio/start ... stop, and check the peak (-16.7 dBFS"
    say "      at the menu; -91 dBFS means the driver did not load)"
}

# --- persistence ---------------------------------------------------------

snapshot() {
    [ -d "$C/WINDOWS" ] || die "no installed C: to snapshot (run 'install' first)"
    step "snapshot"
    tar -C "$ORACLE_DIR" -czf "$SNAP" c
    say "wrote $SNAP ($(du -h "$SNAP" | cut -f1))"
}

restore() {
    [ -f "$SNAP" ] || return 1
    step "restore"
    rm -rf "$C"; tar -C "$ORACLE_DIR" -xzf "$SNAP"
    say "restored C: from $SNAP"
}

# --- run / capture / verify ---------------------------------------------

sync_machine() {
    # The emulated chip follows the installed display driver, and it is not
    # cosmetic (svga()): svga256.drv sets a legacy ET4000 mode, s3trio.drv
    # programs the Trio64. Deriving it from SYSTEM.INI keeps a restored C: (or a
    # snapshot from an earlier session) bootable without re-running an installer.
    _ini="$C/WINDOWS/SYSTEM.INI"
    [ -f "$_ini" ] || return 0
    if grep -qiE "^display\.drv=svga256" "$_ini"; then
        set_machine svga_et4000
    elif grep -qiE "^display\.drv=s3trio" "$_ini"; then
        set_machine svga_s3
    fi
}

boot_game() {
    # Always from a cold boot: `run` must not type into a live Program Manager
    # (that goes to whatever window has focus), and a warm restart is exactly
    # what leaves the adapter in SVGA 800x600x16.
    step "cold boot"
    stop >/dev/null 2>&1 || true
    fix_vdd || die "cannot prepare the guest offline"
    sync_machine
    start
    step "booting the game"
    send "win c:\\jungle\\jungle.exe\r"
    # 640x480x256 is the mode the game requires; a warm restart can leave the
    # adapter in SVGA 800x600x16, where the game refuses. Two BIOS numbers give
    # it: 0x101 through the S3 driver's VESA path, and 0x2E through the generic
    # VESA256 driver on the emulated ET4000 (see svga()).
    _n=0
    while [ "$_n" -lt ${ORACLE_BOOT_TIMEOUT:-240} ]; do
        _info=$(api GET video/frame/info 2>/dev/null || true)
        _mode=$(printf '%s' "$_info" | python3 -c 'import json,sys
try: d=json.load(sys.stdin); print(d.get("video_mode",{}).get("bios_mode_number",""))
except Exception: print("")' 2>/dev/null || true)
        case "$_mode" in
        257) say "VESA 0x101 (640x480x256) up after ${_n}s"; return 0 ;;
        46)  say "mode 0x2E (640x480x256, ET4000) up after ${_n}s"; return 0 ;;
        esac
        sleep 3; _n=$((_n + 3))
    done
    warn "adapter never reached 640x480x256; see findings/oracle_timebase.md"
    if ! grep -qi "s3" "$C/WINDOWS/SYSTEM.INI" 2>/dev/null; then
        warn "SYSTEM.INI has no S3 display driver: Windows is running its VGA"
        warn "(640x480x16) driver, so the game stops at 'requires 256 colors'."
        warn "Set ORACLE_DRIVER, run 'tools/oracle.sh driver', and snapshot."
    fi
    return 1
}

wait_menu() {   # wait_menu [timeout_s]
    # "640x480x256" is only the adapter mode: the game reaches it for its
    # *title* screen (Timon & Pumbaa on the waterfall, a different container
    # with a different palette) and only shows the menu a minute or two later.
    # Everything the engine renders and compare_frames.py diffs is the menu, so
    # the gate is the palette: a menu frame is 100% `expand6()` of a JUNGMAIN
    # entry, a title frame about 7% (tools/menu_gate.py).
    _limit=${1:-${ORACLE_MENU_TIMEOUT:-300}}
    step "waiting for the menu"
    _n=0
    while [ "$_n" -lt "$_limit" ]; do
        curl -sS -m 20 -H "Authorization: Bearer $(cat "$TOKEN_FILE")" \
             -H 'X-Client: oracle' -H 'Accept: image/png' \
             "$API/video/frame" -o "$ORACLE_DIR/menu_probe.png" 2>/dev/null || true
        if python3 "$REPO/tools/menu_gate.py" \
                --container "$JUNGLE_DATA/JUNGMAIN.BIN" \
                --frame "$ORACLE_DIR/menu_probe.png" >/dev/null 2>&1; then
            say "menu up after ${_n}s"
            return 0
        fi
        sleep 5; _n=$((_n + 5))
    done
    warn "menu not up after ${_limit}s: still on the title screen? (findings/oracle.md)"
    return 1
}

pointer() {   # pointer X Y [--click] [--blind] [--capture FILE]
    _x=$1; _y=$2; shift 2 || true
    python3 "$REPO/tools/oracle_mouse.py" move "$_x" "$_y" \
        --port "$ORACLE_PORT" --token "$TOKEN_FILE" "$@" || return 1
}

capture() {   # capture [count] [interval_ms]
    _count=${1:-1}; _ms=${2:-300}
    start
    wait_menu || warn "capturing anyway; the gate will fail on a title frame"
    mkdir -p "$REFS"
    step "capture"
    _i=0
    while [ "$_i" -lt "$_count" ]; do
        _name="JUNGMAIN_menu"
        [ "$_count" -gt 1 ] && _name=$(printf 'JUNGMAIN_menu_%03d' "$_i")
        curl -sS -m 20 -H "Authorization: Bearer $(cat "$TOKEN_FILE")" \
             -H 'X-Client: oracle' -H 'Accept: image/png' \
             "$API/video/frame" -o "$REFS/$_name.png"
        curl -sS -m 20 -H "Authorization: Bearer $(cat "$TOKEN_FILE")" \
             -H 'X-Client: oracle' -H 'Accept: application/octet-stream' \
             "$API/video/frame" -o "$REFS/$_name.raw.bin"
        api GET video/frame/info > "$REFS/$_name.info.json"
        api GET video/text > "$REFS/$_name.text.json"
        say "  $REFS/$_name.png"
        _i=$((_i + 1))
        [ "$_i" -lt "$_count" ] && sleep "$(python3 -c "print(${_ms}/1000)")"
    done
    say "reference frames are copyrighted: they stay in $REFS"
}

verify() {
    step "verify"
    _info=$(api GET video/frame/info 2>/dev/null || true)
    _mode=$(printf '%s' "$_info" | python3 -c 'import json,sys
try: print(json.load(sys.stdin).get("video_mode",{}).get("bios_mode_number",""))
except Exception: print("")' 2>/dev/null || true)
    case "$_mode" in
    257|46) : ;;   # 0x101 (S3 VESA path) or 0x2E (generic driver on ET4000)
    *)
        warn "adapter is not in 640x480x256: bios_mode ${_mode:-unknown}"
        warn "restart the instance and boot again before trusting any number"
        return 1 ;;
    esac
    _ref=$(ls -t "$REFS"/JUNGMAIN_menu*.png 2>/dev/null | head -1)
    [ -n "$_ref" ] || die "no reference frame: run 'tools/oracle.sh capture' first"
    [ -f "$REPO/build/jg_dump_frame" ] || die "build the engine first (build/jg_dump_frame missing)"
    say "reference: $_ref"
    # --allow-unexplained: the only colour outside the container palette in a
    # shipped menu frame is pure white, 73 px -- the Windows mouse cursor drawn
    # over the game. It is excluded from the diff either way (counted as
    # unpainted), so refusing to diff would only hide the number.
    python3 "$REPO/tools/compare_frames.py" \
        --container "$JUNGLE_DATA/JUNGMAIN.BIN" \
        --reference "$_ref" \
        --allow-unexplained \
        --json "$REFS/compare.json"
}

# smoke: prove the *engine* renders VESA 640x480x256, with no Windows in the
# way. Builds tools/vtest.S into VTEST.COM, cold boots to the DOS prompt, runs
# it, captures a frame and requires the rolling pattern to be visible. When the
# oracle's frame is black this is the measurement that says whether the fault
# is the engine or a display driver that never draws (findings/oracle.md).
smoke() {
    need python3; need curl
    command -v as >/dev/null 2>&1 || die "missing dependency: as (GNU assembler)"
    command -v ld >/dev/null 2>&1 || die "missing dependency: ld"
    step "engine smoke test: VESA 0x101 + DAC + capture (no Windows)"
    _tmp=$ORACLE_DIR/smoke
    mkdir -p "$_tmp" "$C/TEST"
    as --32 -o "$_tmp/vtest.o" "$REPO/tools/vtest.S"
    ld -m elf_i386 -Ttext 0x100 --oformat binary -o "$C/TEST/VTEST.COM" "$_tmp/vtest.o"
    say "  built C:\\TEST\\VTEST.COM ($(wc -c < "$C/TEST/VTEST.COM") bytes)"
    stop >/dev/null 2>&1 || true
    start
    sleep 2
    send 'c:\test\vtest.com\r'
    sleep 5
    _raw=$_tmp/vtest.raw.bin
    curl -sS -m 20 -H "Authorization: Bearer $(cat "$TOKEN_FILE")" \
         -H 'X-Client: oracle' -H 'Accept: application/octet-stream' \
         "$API/video/frame" -o "$_raw"
    if python3 - "$_raw" <<'PY'
import sys
raw = open(sys.argv[1], 'rb').read()[15:]   # 15-byte frame header
w, h, pitch = 640, 480, 2560
painted = sum(1 for i in range(0, len(raw), 4) if raw[i] | raw[i+1] | raw[i+2])
rows = set()
for y in range(0, h, 2):
    base = y * pitch
    if any(raw[base + x * 4] or raw[base + x * 4 + 1] or raw[base + x * 4 + 2]
           for x in range(0, w, 2)):
        rows.add(y)
print("  %d non-black pixels, %d distinct bytes" % (painted, len(set(raw))))
print("  rows with content: %s" % (("%d..%d" % (min(rows), max(rows))) if rows else "none"))
ok = painted > 60000 and rows and max(rows) < 110
print("  %s" % ("PASS: the engine paints VESA 0x101 through the standard DAC"
                if ok else "FAIL: no pattern -- the engine or the capture is broken"))
sys.exit(0 if ok else 1)
PY
    then
        _rc=0
    else
        _rc=1
    fi
    stop >/dev/null 2>&1 || true
    return $_rc
}

doctor() {
    step "environment"
    _yes() { printf '  [x] %s\n' "$*"; }
    _no()  { printf '  [ ] %s\n' "$*"; }
    [ -x "$DOSBOX_BIN" ] && _yes "engine: $DOSBOX_BIN" || _no "engine missing: $DOSBOX_BIN"
    for t in curl python3 mcopy unzip tar; do
        command -v "$t" >/dev/null 2>&1 && _yes "$t" || _no "$t"
    done
    [ -f "$ORACLE_ZIP" ] && _yes "Win 3.1 media: $ORACLE_ZIP" || _no "Win 3.1 media: set ORACLE_ZIP"
    [ -f "$SRC/SETUP.EXE" ] && _yes "merged install source" || _no "not prepared (run prep)"
    [ -f "$C/WINDOWS/WIN.COM" ] && _yes "Windows installed in C:" || _no "Windows not installed (run install)"
    if grep -qi "svga256" "$C/WINDOWS/SYSTEM.INI" 2>/dev/null; then
        _yes "generic SVGA 256-colour driver selected (no blitter path)"
    elif grep -qi "s3" "$C/WINDOWS/SYSTEM.INI" 2>/dev/null; then
        _yes "S3 display driver referenced by SYSTEM.INI"
    else
        _no "no 256-colour driver installed (set ORACLE_DRIVER/ORACLE_SVGA, run driver/svga)"
    fi
    [ -f "$SNAP" ] && _yes "snapshot: $SNAP" || _no "no snapshot (run snapshot after a good install)"
    [ -d "$C/JUNGLE" ] && _yes "game files in C:\\JUNGLE" || _no "game files missing (run prep)"
    if running; then
        _yes "instance running (pid $(cat "$PIDFILE"))"
        _mode=$(api GET video/frame/info 2>/dev/null | python3 -c 'import json,sys
try: print(json.load(sys.stdin).get("video_mode",{}).get("bios_mode_number",""))
except Exception: print("")' 2>/dev/null || true)
        case "$_mode" in
        257) _yes "640x480x256 (VESA 0x101, S3 path)" ;;
        46)  _yes "640x480x256 (mode 0x2E, ET4000 path)" ;;
        *)   _no "video mode ${_mode:-?} (640x480x256 wanted)" ;;
        esac
    else
        _no "instance not running (run start)"
    fi
    ls "$REFS"/*.png >/dev/null 2>&1 && _yes "reference frames in $REFS" || _no "no reference frames (run capture)"
}

usage() { sed -n '2,40p' "$0" | sed 's/^# \{0,1\}//'; }

cmd=${1:-usage}; shift 2>/dev/null || true
case "$cmd" in
    prep)     prep ;;
    start)    start ;;
    stop)     stop ;;
    status)   doctor ;;
    doctor)   doctor ;;
    text)     screen ;;
    pointer)  pointer "$@" ;;
    type)     type_text "$*" ;;                  # literal, no Enter
    key)      key "$1" ;;                        # one KBD_* press+release
    send)     send "$*" ;;                       # \r = Enter
    install)  install ;;
    reset)    reset ;;
    firstrun) start; firstrun ;;
    driver)   driver ;;
    snd)      snd ;;
    svga)     svga ;;
    snapshot) snapshot ;;
    restore)  restore || die "no snapshot to restore" ;;
    run)      boot_game && wait_menu ;;
    capture)  capture "$@" ;;
    verify)   verify ;;
    smoke)    smoke ;;
    reboot)
        # Cold-boot the guest: the warm path is what loses 256-colour mode.
        stop; start; boot_game ;;
    all)
        take_lock
        prep
        restore || install
        # The display driver decides the emulated chip (see svga()/driver()), so
        # it has to be settled before the boot. Prefer the generic driver: it is
        # the one the emulator can actually draw with.
        if [ -f "$ORACLE_SVGA/SVGA256.DRV" ]; then
            svga
        elif [ -n "${ORACLE_DRIVER:-}" ]; then
            driver
        else
            warn "no display driver set: set ORACLE_SVGA (preferred) or ORACLE_DRIVER"
        fi
        boot_game
        capture "${1:-1}" "${2:-300}"
        verify
        snapshot ;;
    usage|-h|--help|"") usage ;;
    *) die "unknown command '$cmd' (see tools/oracle.sh usage)" ;;
esac
