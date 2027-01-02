#!/usr/bin/env bash
# Upscaling for OpenGL games made for Linux: runs tests/gl/larger_screen_test.c (an SDL game) with libvkpost-gl.so on a
# 1280x720 screen and checks what the game sees of the screen, its window and the mouse, and what the screen shows. The game is
# told that the screen has fewer pixels, draws that many, and vkPost makes its picture as large as the window.
#
# usage: tests/run-gl-upscaling-tests.sh [build-dir]   (configured with -Dtests=true, with SDL 2)
#
# needs: Xvfb, xdotool and ImageMagick
# optional: openbox (a window manager; without one a few tests are left out); sway, grim and Xwayland for a Wayland session;
#           SANITIZER_PRELOAD=libasan.so:libubsan.so for a sanitizer build of the library

set -u

SRC_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="$(cd "${1:-$SRC_DIR/build}" && pwd)"
LIB="$BUILD_DIR/src/libvkpost-gl.so"
LAYER="$BUILD_DIR/src/libvkpost.so"
GAME="$BUILD_DIR/tests/vkpost-gl-larger-screen-test"
APP="$BUILD_DIR/tests/vkpost-gl-test-app"
STRESS="$BUILD_DIR/tests/vkpost-gl-stress-test"
BETWEEN_LIB="$BUILD_DIR/tests/libvkpost-gl-between.so"
VULKAN_GAME="$BUILD_DIR/tests/vkpost-vulkan-window-test"
WAYS="$BUILD_DIR/tests/vkpost-gl-x11-ways-test"

for file in "$LIB" "$GAME" "$APP"; do
    if [ ! -f "$file" ]; then
        echo "$file not found: build with -Dtests=true and SDL 2 first" >&2
        exit 2
    fi
done

WORK="$(mktemp -d /tmp/vkpost-gl-upscaling-XXXXXX)"
PIDS=()
cleanup() {
    for pid in "${PIDS[@]}"; do kill "$pid" 2>/dev/null; done
    if [ "${FAILED:-0}" = 0 ]; then rm -rf "$WORK"; else echo "logs and pictures are in $WORK (kept)"; fi
}
trap cleanup EXIT

# a screen of its own: its size is what the tests are about
for n in $(seq 100 120); do
    [ -e "/tmp/.X11-unix/X$n" ] && continue
    Xvfb ":$n" -noreset -screen 0 1280x720x24 >"$WORK/xvfb.log" 2>&1 &
    PIDS+=($!)
    export DISPLAY=":$n"
    break
done
for _ in $(seq 50); do xdpyinfo >/dev/null 2>&1 && break; sleep 0.1; done
unset WAYLAND_DISPLAY XDG_SESSION_TYPE SDL_VIDEODRIVER SDL_VIDEO_DRIVER GAMESCOPE_WAYLAND_DISPLAY
export XDG_CACHE_HOME="$WORK/cache" XDG_CONFIG_HOME="$WORK/config" VKPOST_LOG_LEVEL=info
export VKPOST_CONFIG_FILE="$WORK/vkPost.conf"
: >"$VKPOST_CONFIG_FILE"
MANAGER=0
if command -v openbox >/dev/null; then
    openbox >"$WORK/openbox.log" 2>&1 &
    PIDS+=($!)
    MANAGER=1
    sleep 1
fi
PRELOAD="${SANITIZER_PRELOAD:+$SANITIZER_PRELOAD:}$LIB"

PASSED=0
FAILED=0
FAILED_NAMES=()
pass() { echo "PASS  $1"; PASSED=$((PASSED + 1)); }
fail() { echo "FAIL  $1: $2"; FAILED=$((FAILED + 1)); FAILED_NAMES+=("$1"); }
finish_test() { if [ -z "$2" ]; then pass "$1"; else fail "$1" "$2"; fi; }

pixel() { convert "$1" -crop "1x1+$2+$3" +repage -depth 8 -format '%[fx:round(255*u.r)],%[fx:round(255*u.g)],%[fx:round(255*u.b)]' info: 2>/dev/null; }
near() { awk -v a="$1" -v b="$2" -v by="${3:-4}" 'BEGIN { if (split(a, x, ",") != 3 || split(b, y, ",") != 3) exit 1; for (i = 1; i <= 3; i++) { d = x[i] - y[i]; if (d < -by || d > by) exit 1 } exit 0 }'; }

# shot <window> <file>: "import" waits for a click on a window if it's told none, so not without one, and not for ever
shot() { [ -n "$1" ] && timeout 30 import -window "$1" "$2" 2>/dev/null; }

# start <name> <VKPOST_CONFIG> [options of the game]: until it has drawn its frames and waits; sets GAME_PID and LOG
start() {
    local name="$1" config="$2"
    shift 2
    LOG="$WORK/$name.log"
    VKPOST_CONFIG="$config" LD_PRELOAD="$PRELOAD" timeout 300 "$GAME" --hold "$@" >"$LOG" 2>&1 &
    GAME_PID=$!
    for _ in $(seq 1200); do
        grep -q '^ready' "$LOG" && break
        kill -0 "$GAME_PID" 2>/dev/null || break
        sleep 0.1
    done
    sleep 0.3
}
# the game ends by itself with a click of the right button; its errors are in STOPPED
stop() {
    local problems=""
    xdotool mousemove 640 300 click 3 2>/dev/null
    for _ in $(seq 100); do kill -0 "$GAME_PID" 2>/dev/null || break; sleep 0.1; done
    if kill -0 "$GAME_PID" 2>/dev/null; then
        kill "$GAME_PID" 2>/dev/null
        [ "${NO_CLICK:-0}" = 1 ] || problems+="a click didn't end it; "
        wait "$GAME_PID" 2>/dev/null
    else
        wait "$GAME_PID"
        local code=$?
        [ "$code" -eq 0 ] || problems+="exit code $code; "
        grep -q '^end' "$LOG" || problems+="it didn't end by itself; "
    fi
    grep -q '^ready' "$LOG" || problems+="no frames ($(grep -m1 'SDL_' "$LOG")); "
    grep -q '^wrong: 0' "$LOG" || problems+="the game doesn't find what it drew ($(grep -m1 '^wrong' "$LOG")); "
    grep -q '^gl error: 0x0' "$LOG" || problems+="$(grep -m1 '^gl error' "$LOG"); "
    grep -qE 'ERROR: AddressSanitizer|runtime error:' "$LOG" && problems+="sanitizer report; "
    grep -q 'X Error' "$LOG" && problems+="X error; "
    STOPPED="$problems"
}
said() { sed -n "s/^$1: //p" "$LOG" | tail -n1; }
# expect <what the game says> <value>
expect() { [ "$(said "$1")" = "$2" ] || echo "$1 is $(said "$1"), not $2; "; }
# the picture in fullscreen. INTEGER=N: each of the game's pixels is NxN of the screen's, exactly
picture() {
    local file="$WORK/$(basename "$LOG" .log).png" problems="" x color
    shot root "$file"
    for x in $(seq 200 $((199 + 4 * ${INTEGER:-0}))); do
        color=255,255,255
        [ $((x / ${INTEGER:-1} % 2)) = 1 ] && color=0,0,0
        near "$(pixel "$file" "$x" 300)" "$color" || problems+="column $x is $(pixel "$file" "$x" 300), not $color; "
    done
    near "$(pixel "$file" 1240 40)" 255,0,0 || problems+="upper right $(pixel "$file" 1240 40); "
    near "$(pixel "$file" 1240 700)" 0,255,0 || problems+="lower right $(pixel "$file" 1240 700); "
    near "$(pixel "$file" 700 100)" 0,0,102 || problems+="right half $(pixel "$file" 700 100); "
    echo "$problems"
}
# full <name> <VKPOST_CONFIG> <size the game sees> [options]: fullscreen, from the start to the end
full() {
    local name="$1" config="$2" size="$3" problems=""
    shift 3
    start "$name" "$config" "$@"
    problems+="$(expect desktop "$size")$(expect modes "$size")$(expect window "$size")$(expect drawable "$size")$(expect viewport "0,0 $size")$(expect 'first viewport' "0,0 $size")"
    problems+="$(picture)"
    stop
    problems+="$STOPPED"
    [ "$size" = 1280x720 ] || grep -q "the game renders at $size, the window is 1280x720" "$LOG" || problems+="the log doesn't say how it renders; "
    grep -q 'vkPost err' "$LOG" && problems+="$(grep -m1 'vkPost err' "$LOG"); "
    finish_test "$name" "$problems"
}

echo "== what the game sees and what the screen shows"
INTEGER=1 full off "effects=" 1280x720
INTEGER=2 full integer "effects=;upscale=integer" 640x360
full fsr "effects=;upscale=fsr" 960x540
full nis "effects=;upscale=nis;renderScale=0.6" 768x432
full temporal "effects=;upscale=temporal;renderScale=0.5" 640x360
full sharp "effects=;upscale=sharp;renderScale=0.5" 640x360
full bilinear "effects=;upscale=bilinear;renderScale=0.5" 640x360
full resolution "effects=;upscale=fsr;renderResolution=800x450" 800x450
INTEGER=2 full core "effects=;upscale=integer" 640x360 --core
INTEGER=2 full old-version "effects=;upscale=integer" 640x360 --version 2.1
INTEGER=2 full es "effects=;upscale=integer" 640x360 --es
SDL_VIDEO_X11_FORCE_EGL=1 INTEGER=2 full egl "effects=;upscale=integer" 640x360
SDL_VIDEO_X11_FORCE_EGL=1 INTEGER=2 full egl-es "effects=;upscale=integer" 640x360 --es
SDL_VIDEO_X11_FORCE_EGL=1 INTEGER=2 full egl-multisampled "effects=;upscale=integer" 640x360 --samples 4
INTEGER=2 full own-framebuffer "effects=;upscale=integer" 640x360 --own-framebuffer
full effects "effects=cas:smaa;upscale=fsr" 960x540
full hud "effects=cas:hud;upscale=temporal;renderScale=0.5" 640x360
# a resolution that the game has saved, larger than the screen it sees now: the screen's own
INTEGER=2 full saved-mode "effects=;upscale=integer" 640x360 --mode 1280x720
INTEGER=1 full bypass "upscale=fsr;bypass=true" 1280x720
INTEGER=1 full whole-scale "effects=;upscale=fsr;renderScale=1" 1280x720

echo "== the mouse"
start clicks "effects=;upscale=integer"
for at in "0 0" "100 50" "640 360" "1279 719"; do xdotool mousemove $at; sleep 0.2; xdotool click 1; sleep 0.2; done
sleep 0.5
problems=""
clicks="$(sed -n 's/^click: //p' "$LOG" | tr '\n' ' ')"
[ "$clicks" = "0,0 50,25 320,180 639,359 " ] || problems+="clicks at $clicks; "
stop
problems+="$STOPPED"
finish_test clicks "$problems"
for scale in 0.25 0.5 0.6 0.75 0.9; do
    log="$WORK/warp-$scale.log"
    VKPOST_CONFIG="effects=;upscale=fsr;renderScale=$scale" LD_PRELOAD="$PRELOAD" timeout 200 "$GAME" --warp --frames 25 >"$log" 2>&1
    if grep -q '^warps: 0 of 25' "$log"; then pass "warp-$scale"; else fail "warp-$scale" "$(grep '^warp' "$log" | tail -n 2 | tr '\n' ' ')"; fi
done

echo "== windows"
geometry() { xdotool getwindowgeometry "$1" 2>/dev/null | sed -n 's/ *Geometry: //p'; }
# window <name> <size that the game asks for> <real size> <size the game sees> [options]: a game in a window, its picture and the
# mouse in two corners of it. SCALE: renderScale, 0.5 with whole pixels if it isn't set
window() {
    local name="$1" asked="$2" real="$3" size="$4" problems="" id w="${3%x*}" h="${3#*x}" x color pixels=2
    shift 4
    start "$name" "effects=;upscale=${UPSCALE:-integer};renderScale=${SCALE:-0.5}" --window "$asked" "$@"
    for _ in $(seq "${WAIT:-0}"); do
        grep -q "${UNTIL:-^}" "$LOG" && break
        sleep 0.1
    done
    sleep 0.5
    id="$(xdotool search --name 'larger screen test' | tail -n1)"
    [ "$(geometry "$id")" = "$real" ] || problems+="the real window is $(geometry "$id"), not $real; "
    shot "$id" "$WORK/$name.png"
    [ "$size" = "$real" ] && pixels=1
    if [ -z "${UPSCALE:-}" ]; then
        for x in 100 101 102 103; do
            color=255,255,255
            [ $((x / pixels % 2)) = 1 ] && color=0,0,0
            near "$(pixel "$WORK/$name.png" "$x" 100)" "$color" || problems+="column $x is $(pixel "$WORK/$name.png" "$x" 100), not $color; "
        done
    fi
    near "$(pixel "$WORK/$name.png" $((w - 10)) 10)" 255,0,0 && near "$(pixel "$WORK/$name.png" $((w - 10)) $((h - 10)))" 0,255,0 \
        || problems+="its picture: $(pixel "$WORK/$name.png" $((w - 10)) 10) $(pixel "$WORK/$name.png" $((w - 10)) $((h - 10))); "
    xdotool mousemove --window "$id" 0 0; sleep 0.3; xdotool click 1; sleep 0.3
    xdotool mousemove --window "$id" $((w - 1)) $((h - 1)); sleep 0.3; xdotool click 3
    for _ in $(seq 100); do kill -0 "$GAME_PID" 2>/dev/null || break; sleep 0.1; done
    kill "$GAME_PID" 2>/dev/null
    wait "$GAME_PID" 2>/dev/null
    local clicks
    clicks="$(sed -n 's/^click: //p' "$LOG" | tr '\n' ' ')"
    [ "$clicks" = "0,0 $((${size%x*} - 1)),$((${size#*x} - 1)) " ] || problems+="clicks at $clicks; "
    problems+="$(expect wrong 0)$(expect 'gl error' 0x0)"
    grep -qE 'ERROR: AddressSanitizer|runtime error:|X Error|vkPost err' "$LOG" && problems+="$(grep -m1 -E 'ERROR: AddressSanitizer|runtime error:|X Error|vkPost err' "$LOG"); "
    finish_test "$name" "$problems"
}
# as large on the screen as the game wants it, drawn with fewer pixels
window window-resizable 1000x600 1000x600 500x300 --resizable
window window-fixed 1000x600 1000x600 500x300
window window-core 800x600 800x600 400x300 --core
window window-own-framebuffer 800x600 800x600 400x300 --own-framebuffer
UPSCALE=fsr SCALE=0.75 window window-fsr 800x600 800x600 600x450
# as large as the screen that the game sees: it's meant to fill the real one (with a title bar a part of it is outside)
start window-of-the-screen "effects=;upscale=integer" --window 640x360
id="$(xdotool search --name 'larger screen test' | tail -n1)"
problems="$(expect window 640x360)"
[ "$(geometry "$id")" = 1280x720 ] || problems+="the real window is $(geometry "$id"); "
stop
problems+="$STOPPED"
finish_test window-of-the-screen "$problems"
# a game that draws at the size that it asked for, whatever it's told: its window is what it is, and the mouse fits
OWN='not in this window'
rm -rf "$XDG_CACHE_HOME/vkPost"
UNTIL="$OWN" WAIT=300 window window-own-size 800x500 800x500 800x500 --ignore-size
UNTIL="$OWN" WAIT=300 window window-own-size-framebuffer 800x500 800x500 800x500 --ignore-size --own-framebuffer
# a size that the game was told and saved is the same window with the next start, not one that is smaller still
UNTIL=nothing WAIT=60 window window-saves 800x600 800x600 400x300
if grep -qs '^400x300 800x600$' "$XDG_CACHE_HOME"/vkPost/windows-*; then
    window window-saved 400x300 800x600 400x300
else
    fail window-saved "its size isn't in $(ls "$XDG_CACHE_HOME/vkPost" | tr '\n' ' ')"
fi
rm -rf "$XDG_CACHE_HOME/vkPost"
start window "effects=;upscale=integer" --window 1000x600 --resizable
problems="$(expect window 500x300)$(expect drawable 500x300)"
id="$(xdotool search --name 'larger screen test' | tail -n1)"
xdotool windowsize "$id" 700 500
sleep 1
grep -q '^size: 350x250' "$LOG" || problems+="the new size didn't reach the game; "
shot "$id" "$WORK/window.png"
near "$(pixel "$WORK/window.png" 100 100)" 255,255,255 && near "$(pixel "$WORK/window.png" 690 10)" 255,0,0 && near "$(pixel "$WORK/window.png" 690 490)" 0,255,0 || problems+="the picture after it; "
NO_CLICK=1 stop
problems+="$STOPPED"
finish_test window-resized "$problems"
if [ "$MANAGER" = 1 ]; then
    for options in --resizable ""; do
        name="fullscreen-and-back$options"
        LOG="$WORK/$name.log"
        # shellcheck disable=SC2086
        VKPOST_CONFIG="effects=;upscale=integer" LD_PRELOAD="$PRELOAD" timeout 200 "$GAME" --window 600x400 $options --toggle --frames 30 --hold >"$LOG" 2>&1 &
        GAME_PID=$!
        for _ in $(seq 600); do grep -q '^ready' "$LOG" && break; sleep 0.1; done
        problems="$(expect window 300x200)$(expect 'wrong' 0)"
        id="$(xdotool search --name 'larger screen test' | tail -n1)"
        [ "$(geometry "$id")" = 600x400 ] || problems+="the real window is $(geometry "$id"); "
        grep -q '^size: 640x360' "$LOG" || problems+="no fullscreen; "
        kill "$GAME_PID" 2>/dev/null
        wait "$GAME_PID" 2>/dev/null
        finish_test "$name" "$problems"
    done
fi

if [ -f "$LAYER" ] && [ -f "$VULKAN_GAME" ] && command -v vulkaninfo >/dev/null && vulkaninfo --summary >/dev/null 2>&1; then
    echo "== with the Vulkan layer"
    mkdir -p "$WORK/data/vulkan/implicit_layer.d"
    sed "s#\"library_path\": *\"[^\"]*\"#\"library_path\": \"$LAYER\"#" "$BUILD_DIR/config/vkPost.json" >"$WORK/data/vulkan/implicit_layer.d/vkPost.json"
    both() { XDG_DATA_HOME="$WORK/data" ENABLE_VKPOST=1 "$@"; }
    if [ "$MANAGER" = 1 ]; then
        # a game that draws with Vulkan: upscaling is the layer's, its window is what it is. From the second start on it isn't
        # told anything else
        for n in 1 2; do
            LOG="$WORK/vulkan-$n.log"
            both env VKPOST_CONFIG="effects=;upscale=fsr;renderScale=0.5" LD_PRELOAD="$PRELOAD" timeout 100 "$VULKAN_GAME" --fullscreen --swapchain >"$LOG" 2>&1
            problems="$(expect window 1280x720)$(expect swapchain 640x360)"
            [ "$n" = 1 ] || problems+="$(expect desktop 1280x720)"
            finish_test "vulkan-start-$n" "$problems"
        done
        LOG="$WORK/vulkan-window.log"
        rm -rf "$XDG_CACHE_HOME/vkPost/games"
        both env VKPOST_CONFIG="effects=;upscale=fsr;renderScale=0.5" LD_PRELOAD="$PRELOAD" timeout 100 "$VULKAN_GAME" >"$LOG" 2>&1
        finish_test vulkan-window "$(expect window 800x600)$(expect swapchain 400x300)"
    fi
    if command -v glxinfo >/dev/null && LIBGL_ALWAYS_SOFTWARE=1 MESA_LOADER_DRIVER_OVERRIDE=zink __GLX_VENDOR_LIBRARY_NAME=mesa glxinfo -B 2>/dev/null | grep -q 'renderer string: zink'; then
        export LIBGL_ALWAYS_SOFTWARE=1 MESA_LOADER_DRIVER_OVERRIDE=zink __GLX_VENDOR_LIBRARY_NAME=mesa
        INTEGER=2 both full zink "effects=;upscale=integer" 640x360
        both full zink-fsr "effects=cas;upscale=fsr;renderScale=0.5" 640x360
        INTEGER=2 full zink-without-the-layer "effects=;upscale=integer" 640x360
        unset LIBGL_ALWAYS_SOFTWARE MESA_LOADER_DRIVER_OVERRIDE __GLX_VENDOR_LIBRARY_NAME
    else
        echo "== skipping Zink (needs glxinfo and Mesa's Zink)"
    fi
else
    echo "== skipping games with Vulkan (needs the Vulkan layer built, SDL with Vulkan and a driver)"
fi

if command -v sway >/dev/null && command -v grim >/dev/null && command -v Xwayland >/dev/null; then
    echo "== a Wayland session"
    RUNTIME="$WORK/runtime"
    mkdir -p "$RUNTIME"
    chmod 700 "$RUNTIME"
    printf 'output HEADLESS-1 resolution 1280x720\ndefault_border none\nxwayland force\n' >"$WORK/sway.conf"
    env -u DISPLAY XDG_RUNTIME_DIR="$RUNTIME" WLR_BACKENDS=headless WLR_LIBINPUT_NO_DEVICES=1 WLR_RENDERER=pixman sway -c "$WORK/sway.conf" >"$WORK/sway.log" 2>&1 &
    PIDS+=($!)
    sleep 4
    SOCKET="$(cd "$RUNTIME" && ls wayland-* 2>/dev/null | grep -v lock | head -n1)"
    # sway says which X display is its own to the programs that it starts
    env XDG_RUNTIME_DIR="$RUNTIME" SWAYSOCK="$(ls "$RUNTIME"/sway-ipc.*.sock 2>/dev/null | head -n1)" swaymsg -q exec "sh -c 'echo \$DISPLAY >$WORK/xwayland'"
    sleep 1
    XWAYLAND="$(cat "$WORK/xwayland" 2>/dev/null)"
    # wayland <name> <driver SDL is told> <driver it uses> <size>: what the screen shows is the same, upscaled or not
    wayland() {
        local name="$1" told="$2" uses="$3" size="$4" problems=""
        (
            export XDG_RUNTIME_DIR="$RUNTIME" WAYLAND_DISPLAY="$SOCKET" DISPLAY="$XWAYLAND" XDG_SESSION_TYPE=wayland SDL_VIDEODRIVER="$told"
            start "$name" "effects=;upscale=integer"
            grim "$WORK/$name.png"
            kill "$GAME_PID"
        ) 2>/dev/null
        LOG="$WORK/$name.log"
        problems="$(expect driver "$uses")$(expect window "$size")$(expect wrong 0)"
        near "$(pixel "$WORK/$name.png" 1240 700)" 0,255,0 || problems+="lower right $(pixel "$WORK/$name.png" 1240 700); "
        near "$(pixel "$WORK/$name.png" 1240 40)" 255,0,0 || problems+="upper right $(pixel "$WORK/$name.png" 1240 40); "
        finish_test "$name" "$problems"
    }
    if [ -n "$SOCKET" ] && [ -n "$XWAYLAND" ]; then
        wayland wayland-to-x11 "wayland,x11" x11 640x360
        wayland xwayland x11 x11 640x360
        # (it's told to use Wayland only: it does, without upscaling)
        wayland wayland-only wayland wayland 1280x720
    else
        fail wayland "sway or Xwayland didn't start"
    fi
else
    echo "== skipping a Wayland session (needs sway, grim and Xwayland)"
fi

echo "$PASSED passed, $FAILED failed${FAILED_NAMES[*]:+: ${FAILED_NAMES[*]}}"
[ "$FAILED" -eq 0 ]
