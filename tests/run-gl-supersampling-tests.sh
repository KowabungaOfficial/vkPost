#!/usr/bin/env bash
# Supersampling for OpenGL games made for Linux: runs tests/gl/larger_screen_test.c (an SDL game) with libvkpost-gl.so on a
# 1280x720 screen and checks what the game sees of the screen, its window and the mouse, and what the screen shows. The game
# draws black and white columns one pixel wide: they are an even grey (188, the average of light) if its picture really had more
# pixels and was scaled down right.
#
# usage: tests/run-gl-supersampling-tests.sh [build-dir]   (configured with -Dtests=true, with SDL 2)
#
# needs: Xvfb, xdotool and ImageMagick
# optional: openbox (a window manager; without one a few tests are left out); sway, grim and Xwayland for Wayland sessions; the
#           Vulkan layer built and a Vulkan driver, for games that draw with Vulkan and for Mesa's Zink;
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

WORK="$(mktemp -d /tmp/vkpost-gl-supersampling-XXXXXX)"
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
# the picture in fullscreen: <columns' color> [how far off it may be]
picture() {
    local file="$WORK/$(basename "$LOG" .log).png" problems=""
    shot root "$file"
    near "$(pixel "$file" 200 300)" "$1" "${2:-4}" && near "$(pixel "$file" 201 300)" "$1" "${2:-4}" || problems+="columns $(pixel "$file" 200 300) $(pixel "$file" 201 300), not $1; "
    near "$(pixel "$file" 1240 40)" 255,0,0 || problems+="upper right $(pixel "$file" 1240 40); "
    near "$(pixel "$file" 1240 700)" 0,255,0 || problems+="lower right $(pixel "$file" 1240 700); "
    near "$(pixel "$file" 700 100)" 0,0,102 || problems+="right half $(pixel "$file" 700 100); "
    echo "$problems"
}
# full <name> <VKPOST_CONFIG> <size the game sees> <columns> [options]: fullscreen, from the start to the end.
# BARE=1: no supersampling, the columns are black and white
full() {
    local name="$1" config="$2" size="$3" columns="${4:-}" problems=""
    shift "$(($# < 4 ? $# : 4))"
    start "$name" "$config" "$@"
    problems+="$(expect desktop "$size")$(expect modes "$size")$(expect window "$size")$(expect drawable "$size")$(expect viewport "0,0 $size")$(expect 'first viewport' "0,0 $size")"
    if [ "${BARE:-0}" = 1 ]; then
        shot root "$WORK/$name.png"
        near "$(pixel "$WORK/$name.png" 200 300)" 255,255,255 && near "$(pixel "$WORK/$name.png" 201 300)" 0,0,0 || problems+="columns $(pixel "$WORK/$name.png" 200 300) $(pixel "$WORK/$name.png" 201 300); "
    else
        problems+="$(picture "$columns" "${OFF:-4}")"
    fi
    stop
    problems+="$STOPPED"
    [ "${ERRORS:-0}" = 1 ] || ! grep -q 'vkPost err' "$LOG" || problems+="$(grep -m1 'vkPost err' "$LOG"); "
    finish_test "$name" "$problems"
}
GREY=188,188,188

echo "== what the game sees and what the screen shows"
BARE=1 full off "effects=" 1280x720
full glx "effects=;supersampling=2" 2560x1440 "$GREY"
full glx-core "effects=;supersampling=2" 2560x1440 "$GREY" --core
full glx-old-version "effects=;supersampling=2" 2560x1440 "$GREY" --version 2.1
full glx-es "effects=;supersampling=2" 2560x1440 "$GREY" --es
SDL_VIDEO_X11_FORCE_EGL=1 full egl "effects=;supersampling=2" 2560x1440 "$GREY"
SDL_VIDEO_X11_FORCE_EGL=1 full egl-es "effects=;supersampling=2" 2560x1440 "$GREY" --es
SDL_VIDEO_X11_FORCE_EGL=1 full egl-multisampled "effects=;supersampling=2" 2560x1440 "$GREY" --samples 4
full own-framebuffer "effects=;supersampling=2" 2560x1440 "$GREY" --own-framebuffer
full effects "effects=cas:smaa;supersampling=2" 2560x1440 "$GREY"
# (with a factor this small the filter lets a little of a pattern this fine through)
OFF=40 full x1.25 "effects=;supersampling=1.25" 1600x900 "$GREY"
OFF=12 full x1.5 "effects=;supersampling=1.5" 1920x1080 "$GREY"
full x3 "effects=;supersampling=3" 3840x2160 "$GREY"
full x4 "effects=;supersampling=4" 5120x2880 "$GREY"
OFF=12 full resolution "effects=;supersampling=1920x1080" 1920x1080 "$GREY"
# a resolution that the game has saved, and the screen doesn't have: the screen's own (its mode never changes)
full saved-mode "effects=;supersampling=2" 2560x1440 "$GREY" --mode 1920x1080
BARE=1 full bypass "supersampling=2;bypass=true" 1280x720

echo "== the mouse"
start clicks "effects=;supersampling=2"
for at in "0 0" "100 50" "640 360" "1279 719"; do xdotool mousemove $at; sleep 0.2; xdotool click 1; sleep 0.2; done
sleep 0.5
problems=""
clicks="$(sed -n 's/^click: //p' "$LOG" | tr '\n' ' ')"
[ "$clicks" = "0,0 200,100 1280,720 2559,1439 " ] || problems+="clicks at $clicks; "
stop
problems+="$STOPPED"
finish_test clicks "$problems"
for factor in 2 1.25 1.5 1.7 3; do
    log="$WORK/warp-$factor.log"
    VKPOST_CONFIG="effects=;supersampling=$factor" LD_PRELOAD="$PRELOAD" timeout 200 "$GAME" --warp --frames 25 >"$log" 2>&1
    if grep -q '^warps: 0 of 25' "$log"; then pass "warp-$factor"; else fail "warp-$factor" "$(grep '^warp' "$log" | tail -n 2 | tr '\n' ' ')"; fi
done

echo "== windows"
geometry() { xdotool getwindowgeometry "$1" 2>/dev/null | sed -n 's/ *Geometry: //p'; }
# window <name> <size that the game asks for> <real size> <size the game sees> <columns> [options]: a game in a window, its
# picture and the mouse in two corners of it
window() {
    local name="$1" asked="$2" real="$3" size="$4" columns="$5" problems="" id w="${3%x*}" h="${3#*x}"
    shift 5
    start "$name" "effects=;supersampling=${FACTOR:-2}" --window "$asked" "$@"
    for _ in $(seq "${WAIT:-0}"); do
        grep -q "${UNTIL:-^}" "$LOG" && break
        sleep 0.1
    done
    sleep 0.5
    problems+="$(expect desktop "${DESKTOP:-2560x1440}")"
    id="$(xdotool search --name 'larger screen test' | tail -n1)"
    [ "$(geometry "$id")" = "$real" ] || problems+="the real window is $(geometry "$id"), not $real; "
    shot "$id" "$WORK/$name.png"
    near "$(pixel "$WORK/$name.png" 100 100)" "$columns" "${OFF:-4}" && near "$(pixel "$WORK/$name.png" $((w - 10)) 10)" 255,0,0 && near "$(pixel "$WORK/$name.png" $((w - 10)) $((h - 10)))" 0,255,0 \
        || problems+="its picture: $(pixel "$WORK/$name.png" 100 100) $(pixel "$WORK/$name.png" $((w - 10)) 10) $(pixel "$WORK/$name.png" $((w - 10)) $((h - 10))); "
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
# as large on the screen as the game wants it, drawn with more pixels
window window-resizable 1000x600 1000x600 2000x1200 "$GREY" --resizable
window window-fixed 1000x600 1000x600 2000x1200 "$GREY"
window window-core 800x600 800x600 1600x1200 "$GREY" --core
SDL_VIDEO_X11_FORCE_EGL=1 window window-egl 800x600 800x600 1600x1200 "$GREY" --es
window window-own-framebuffer 800x600 800x600 1600x1200 "$GREY" --own-framebuffer
FACTOR=1.5 OFF=12 DESKTOP=1920x1080 window window-x1.5 800x600 800x600 1200x900 "$GREY"
FACTOR=4 DESKTOP=5120x2880 window window-x4 640x480 640x480 2560x1920 "$GREY"
# one that the game makes larger than the screen has room for: these are the pixels that it wants
window window-larger-than-the-screen 1600x1200 800x600 1600x1200 "$GREY"
# a game that draws at the size that it asked for, whatever it's told: its window is what it is, and the mouse fits
OWN='not in this window'
rm -rf "$XDG_CACHE_HOME/vkPost"
UNTIL="$OWN" WAIT=300 window window-own-size 800x500 800x500 800x500 255,255,255 --ignore-size
UNTIL="$OWN" WAIT=300 window window-upper-left 800x500 800x500 800x500 255,255,255 --upper-left
# a size that the game was told and saved is the same window with the next start, not one that is larger still
UNTIL=nothing WAIT=60 window window-saves 400x300 400x300 800x600 "$GREY"
if grep -qs '^800x600 400x300$' "$XDG_CACHE_HOME"/vkPost/windows-*; then
    window window-saved 800x600 400x300 800x600 "$GREY"
else
    fail window-saved "its size isn't in $(ls "$XDG_CACHE_HOME/vkPost" | tr '\n' ' ')"
fi
rm -rf "$XDG_CACHE_HOME/vkPost"
start window "effects=;supersampling=2" --window 1000x600 --resizable
problems="$(expect window 2000x1200)$(expect drawable 2000x1200)"
id="$(xdotool search --name 'larger screen test' | tail -n1)"
xdotool windowsize "$id" 700 500
sleep 1
grep -q '^size: 1400x1000' "$LOG" || problems+="the new size didn't reach the game; "
shot "$id" "$WORK/window.png"
near "$(pixel "$WORK/window.png" 100 100)" "$GREY" && near "$(pixel "$WORK/window.png" 690 10)" 255,0,0 && near "$(pixel "$WORK/window.png" 690 490)" 0,255,0 || problems+="the picture after it; "
NO_CLICK=1 stop
problems+="$STOPPED"
finish_test window-resized "$problems"
if [ "$MANAGER" = 1 ]; then
    for options in --resizable ""; do
        name="fullscreen-and-back$options"
        LOG="$WORK/$name.log"
        # shellcheck disable=SC2086
        VKPOST_CONFIG="effects=;supersampling=2" LD_PRELOAD="$PRELOAD" timeout 200 "$GAME" --window 600x400 $options --toggle --frames 30 --hold >"$LOG" 2>&1 &
        GAME_PID=$!
        for _ in $(seq 600); do grep -q '^ready' "$LOG" && break; sleep 0.1; done
        problems="$(expect window 1200x800)$(expect 'wrong' 0)"
        id="$(xdotool search --name 'larger screen test' | tail -n1)"
        [ "$(geometry "$id")" = 600x400 ] || problems+="the real window is $(geometry "$id"); "
        grep -q '^size: 2560x1440' "$LOG" || problems+="no fullscreen; "
        kill "$GAME_PID" 2>/dev/null
        wait "$GAME_PID" 2>/dev/null
        finish_test "$name" "$problems"
    done
fi
# (in the C locale: SDL finds no fonts for UTF-8 ones on a screen without any, with and without vkPost)
LC_ALL=C start message-box "effects=;supersampling=2" --message-box &
id=""
for _ in $(seq 100); do
    id="$(xdotool search --name 'A message' 2>/dev/null | tail -n1)"
    [ -n "$id" ] && break
    sleep 0.1
done
sleep 1
size="$(xdotool getwindowgeometry "$id" 2>/dev/null | sed -n 's/ *Geometry: //p')"
shot "$id" "$WORK/message-box.png"
problems=""
# as large as without vkPost, and not cut off: the button is in the middle of the lower half
[ "${size%x*}" -gt 200 ] 2>/dev/null || problems+="its window is $size; "
near "$(pixel "$WORK/message-box.png" $((${size%x*} / 2 - 30)) $((${size#*x} - 40)))" 105,102,99 || problems+="no button; "
xdotool mousemove --window "$id" $((${size%x*} / 2)) $((${size#*x} - 40)) click 1 2>/dev/null
wait %% 2>/dev/null
pkill -f "$GAME --hold --message-box" 2>/dev/null
finish_test message-box "$problems"
SDL_FRAMEBUFFER_ACCELERATION=0 start software "effects=;supersampling=2" --software --window 800x600 --frames 40
id="$(xdotool search --name 'larger screen test' | tail -n1)"
shot "$id" "$WORK/software.png"
problems="$(expect window 800x600)"
near "$(pixel "$WORK/software.png" 790 590)" 0,255,0 || problems+="its lower right corner is $(pixel "$WORK/software.png" 790 590); "
finish_test without-opengl "$problems"
pkill -f "$GAME --hold --software" 2>/dev/null

echo "== programs that use X11 themselves"
for options in "--api glx --profile core" "--api glx --profile legacy" "--api glx --load dlsym" "--api glx --fbo" "--api egl" "--api egl --profile es" "--api glx --resize-at 3" \
    "--api egl --depth fbo" "--api glx --partial"; do
    name="x11 ${options//--/}"
    name="$(echo "$name" | tr -s ' ' '-')"
    log="$WORK/$name.log"
    VKPOST_CONFIG="effects=color;colorSaturation=0;supersampling=2" LD_PRELOAD="$PRELOAD" timeout 200 "$APP" --size 1400x1000 --frames 6 --debug $options >"$log" 2>&1
    code=$?
    problems=""
    [ "$code" -eq 0 ] || problems+="exit code $code; "
    grep -q '^state ok' "$log" || problems+="$(grep -m1 '^state' "$log" || echo 'no state report'); "
    grep -q '^gl errors: 0' "$log" || problems+="OpenGL errors; "
    grep -q 'GL DEBUG ERROR' "$log" && problems+="$(grep -m1 'GL DEBUG ERROR' "$log"); "
    grep -q 'the game renders at 1400x1000, the window is 700x500' "$log" || problems+="not supersampled; "
    near "$(awk '/^pixel top/ { print $3 }' "$log")" 84,84,84 && near "$(awk '/^pixel bottom/ { print $3 }' "$log")" 62,62,62 || problems+="$(grep '^pixel' "$log" | head -n2 | tr '\n' ' '); "
    finish_test "$name" "$problems"
done
# one that doesn't care for its window's size: the window is what it is
log="$WORK/ignores-events.log"
VKPOST_CONFIG="effects=color;colorSaturation=0;supersampling=2" LD_PRELOAD="$PRELOAD" timeout 200 "$APP" --size 320x300 --frames 310 >"$log" 2>&1
grep -q "$OWN" "$log" && near "$(awk '/^pixel top/ { print $3 }' "$log")" 84,84,84 && near "$(awk '/^pixel bottom/ { print $3 }' "$log")" 62,62,62 && pass ignores-events || fail ignores-events "$(tail -n 5 "$log" | tr '\n' ' ')"
if [ -f "$STRESS" ]; then
    for options in "--threads 6" "--threads 6 --resize --context-churn" "--threads 4 --churn --context-churn --profile es"; do
        name="threads$(echo " ${options#--threads ?}" | tr -d ' ' | tr -s '-' '-')"
        log="$WORK/$name.log"
        VKPOST_CONFIG="effects=cas;supersampling=2;depthCapture=on" LD_PRELOAD="$PRELOAD" timeout 280 "$STRESS" --frames 40 --debug $options >"$log" 2>&1
        code=$?
        problems=""
        [ "$code" -eq 0 ] || problems+="exit code $code; "
        grep -q '^done' "$log" || problems+="not done; "
        grep -q 'GL DEBUG ERROR\|errors [1-9]' "$log" && problems+="$(grep -m1 'GL DEBUG ERROR\|errors [1-9]' "$log"); "
        [ "$(grep -c 'the game sees' "$log")" = 1 ] || problems+="not supersampled; "
        finish_test "$name" "$problems"
    done
fi

if [ -f "$WAYS" ]; then
    echo "== other ways to use X11"
    # way <name> <the size of its window> <columns> <supersampled: 1, 0> [the size of the screen that it sees]
    way() {
        LOG="$WORK/way-$1.log"
        VKPOST_CONFIG="effects=;supersampling=2" LD_PRELOAD="$PRELOAD" timeout 100 "$WAYS" "$1" >"$LOG" 2>&1 &
        GAME_PID=$!
        for _ in $(seq 600); do
            grep -q '^ready' "$LOG" && break
            kill -0 "$GAME_PID" 2>/dev/null || break
            sleep 0.1
        done
        sleep 0.3
        local problems
        problems="$(expect screen "${5:-$2}")$(expect window "$2")$(expect 'gl error' 0x0)"
        if [ "$4" = 1 ]; then
            problems+="$(picture "$3")"
        else
            shot root "$WORK/way-$1.png"
            near "$(pixel "$WORK/way-$1.png" 200 300)" 255,255,255 && near "$(pixel "$WORK/way-$1.png" 201 300)" 0,0,0 || problems+="columns $(pixel "$WORK/way-$1.png" 200 300) $(pixel "$WORK/way-$1.png" 201 300); "
            near "$(pixel "$WORK/way-$1.png" 1240 40)" 255,0,0 && near "$(pixel "$WORK/way-$1.png" 1240 700)" 0,255,0 || problems+="its right corners aren't where they belong; "
        fi
        [ "$(grep -c 'supersampling: the game renders at' "$LOG")" = "$4" ] || problems+="$(grep -m1 'supersampling: ' "$LOG" || echo 'not supersampled'); "
        grep -qE 'ERROR: AddressSanitizer|runtime error:|X Error' "$LOG" && problems+="$(grep -m1 -E 'ERROR: AddressSanitizer|runtime error:|X Error' "$LOG"); "
        kill "$GAME_PID" 2>/dev/null
        wait "$GAME_PID" 2>/dev/null
        finish_test "way-$1" "$problems"
    }
    way plain 2560x1440 "$GREY" 1
    # a mouse that the game steers with turns as far as without supersampling (the first few movements may be twice as far)
    LOG="$WORK/steer.log"
    VKPOST_CONFIG="effects=;supersampling=2" LD_PRELOAD="$PRELOAD" timeout 100 "$WAYS" steer >"$LOG" 2>&1 &
    GAME_PID=$!
    for _ in $(seq 600); do grep -q '^ready' "$LOG" && break; sleep 0.1; done
    move() { for _ in $(seq "$1"); do xdotool mousemove_relative -- "$2" 0; sleep 0.15; done; }
    move 5 10
    sleep 0.5
    BEFORE="$(said turned)"
    move 10 10
    sleep 0.5
    TURNED=$(($(said turned) - BEFORE))
    if [ "$TURNED" = 100 ]; then pass steer; else fail steer "100 pixels turned the player by $TURNED"; fi
    kill "$GAME_PID" 2>/dev/null
    wait "$GAME_PID" 2>/dev/null
    way two-connections 2560x1440 "$GREY" 1
    way screen 2560x1440 "$GREY" 1
    if command -v xrandr >/dev/null; then way xrandr 2560x1440 "$GREY" 1; else echo "== skipping xrandr (not installed)"; fi
    # these know the screen's real size, so nothing is larger for them, and they get what they expect
    way xcb 1280x720 "" 0
    way foreign 1280x720 "" 0 2560x1440
fi

echo "== when something is in the way"
# a crash in vkPost: the game goes on, its picture is scaled without vkPost's shaders (128: the average of the numbers).
# (the sanitizers end a program that crashes)
if [ -z "${SANITIZER_PRELOAD:-}" ]; then
    for at in 1 4; do
        ERRORS=1 VKPOST_TEST_GL_CRASH_AT=$at full "crash-in-frame-$at" "effects=cas;supersampling=2" 2560x1440 128,128,128
    done
    ERRORS=1 VKPOST_TEST_GL_CRASH_AT=2 SDL_VIDEO_X11_FORCE_EGL=1 full crash-multisampled "effects=cas;supersampling=2" 2560x1440 128,128,128 --samples 4
    ERRORS=1 VKPOST_TEST_GL_CRASH_AT=2 SDL_VIDEO_X11_FORCE_EGL=1 full crash-es "effects=cas;supersampling=2" 2560x1440 128,128,128 --es
fi
# a driver that is too old for the effects
ERRORS=1 MESA_GL_VERSION_OVERRIDE=3.3 full opengl-3.3 "effects=cas;supersampling=2" 2560x1440 128,128,128 --version 3.3 --core
# another library that gets glXMakeCurrent: vkPost makes its picture current after the frame, or the window is what it is
log="$WORK/between.log"
VKPOST_CONFIG="effects=;supersampling=2" LD_PRELOAD="${SANITIZER_PRELOAD:+$SANITIZER_PRELOAD:}$BETWEEN_LIB:$LIB" timeout 200 "$APP" --size 1400x1000 --frames 10 >"$log" 2>&1
near "$(awk '/^pixel top/ { print $3 }' "$log")" 204,51,51 && grep -q 'the game renders at 1400x1000' "$log" && pass between || fail between "$(grep '^pixel top\|vkPost err' "$log" | tr '\n' ' ')"
log="$WORK/between-each.log"
BETWEEN=each VKPOST_CONFIG="effects=;supersampling=2" LD_PRELOAD="${SANITIZER_PRELOAD:+$SANITIZER_PRELOAD:}$BETWEEN_LIB:$LIB" timeout 200 "$APP" --size 1400x1000 --frames 12 >"$log" 2>&1
near "$(awk '/^pixel top/ { print $3 }' "$log")" 204,51,51 && grep -q "another library, loaded before vkPost's" "$log" && pass between-each || fail between-each "$(grep '^pixel top\|vkPost err' "$log" | tr '\n' ' ')"

if [ -f "$LAYER" ] && [ -f "$VULKAN_GAME" ] && command -v vulkaninfo >/dev/null && vulkaninfo --summary >/dev/null 2>&1; then
    echo "== with the Vulkan layer"
    mkdir -p "$WORK/data/vulkan/implicit_layer.d"
    sed "s#\"library_path\": *\"[^\"]*\"#\"library_path\": \"$LAYER\"#" "$BUILD_DIR/config/vkPost.json" >"$WORK/data/vulkan/implicit_layer.d/vkPost.json"
    both() { XDG_DATA_HOME="$WORK/data" ENABLE_VKPOST=1 "$@"; }
    if [ "$MANAGER" = 1 ]; then
        # a game that draws with Vulkan: supersampling is the layer's, its window is what it is. From the second start on it
        # isn't told anything else
        for n in 1 2; do
            LOG="$WORK/vulkan-$n.log"
            both env VKPOST_CONFIG="effects=;supersampling=2" LD_PRELOAD="$PRELOAD" timeout 100 "$VULKAN_GAME" --fullscreen --swapchain >"$LOG" 2>&1
            problems="$(expect window 1280x720)$(expect swapchain 2560x1440)"
            [ "$n" = 1 ] || problems+="$(expect desktop 1280x720)"
            finish_test "vulkan-start-$n" "$problems"
        done
        LOG="$WORK/vulkan-window.log"
        rm -rf "$XDG_CACHE_HOME/vkPost/games"
        both env VKPOST_CONFIG="effects=;supersampling=2" LD_PRELOAD="$PRELOAD" timeout 100 "$VULKAN_GAME" >"$LOG" 2>&1
        finish_test vulkan-window "$(expect window 800x600)$(expect swapchain 1600x1200)"
    fi
    if command -v glxinfo >/dev/null && LIBGL_ALWAYS_SOFTWARE=1 MESA_LOADER_DRIVER_OVERRIDE=zink __GLX_VENDOR_LIBRARY_NAME=mesa glxinfo -B 2>/dev/null | grep -q 'renderer string: zink'; then
        export LIBGL_ALWAYS_SOFTWARE=1 MESA_LOADER_DRIVER_OVERRIDE=zink __GLX_VENDOR_LIBRARY_NAME=mesa
        both full zink "effects=;supersampling=2" 2560x1440 "$GREY"
        full zink-without-the-layer "effects=;supersampling=2" 2560x1440 "$GREY"
        unset LIBGL_ALWAYS_SOFTWARE MESA_LOADER_DRIVER_OVERRIDE __GLX_VENDOR_LIBRARY_NAME
    else
        echo "== skipping Zink (needs glxinfo and Mesa's Zink)"
    fi
else
    echo "== skipping games with Vulkan (needs the Vulkan layer built, SDL with Vulkan and a driver)"
fi

# A program that asks the X server about everything that vkPost answers for it, in every way there is: on this screen with
# supersampling it must see what it sees on one that really is as large, by a pixel or two that are lost in rounding
SAME="$BUILD_DIR/tests/vkpost-gl-x11-same-screen-test"
if [ -x "$SAME" ]; then
    echo "== the same as on a screen that is as large"
    for kind in "2 2560x1440" "1.5 1920x1080" "3 3840x2160"; do
        read -r factor size <<<"$kind"
        name="same-screen-$factor"
        problems=""
        for n in $(seq 121 140); do
            [ -e "/tmp/.X11-unix/X$n" ] && continue
            Xvfb ":$n" -noreset -screen 0 "${size}x24" >"$WORK/xvfb-large.log" 2>&1 &
            large=$!
            PIDS+=("$large")
            for _ in $(seq 50); do DISPLAY=":$n" xdpyinfo >/dev/null 2>&1 && break; sleep 0.1; done
            DISPLAY=":$n" timeout 60 "$SAME" >"$WORK/$name-real.txt" 2>&1 || problems+="exit code $? on the large screen; "
            kill "$large"
            break
        done
        # (a screen without a window manager, like the large one)
        for n in $(seq 121 140); do
            [ -e "/tmp/.X11-unix/X$n" ] && continue
            Xvfb ":$n" -noreset -screen 0 1280x720x24 >"$WORK/xvfb-small.log" 2>&1 &
            small=$!
            PIDS+=("$small")
            for _ in $(seq 50); do DISPLAY=":$n" xdpyinfo >/dev/null 2>&1 && break; sleep 0.1; done
            DISPLAY=":$n" VKPOST_CONFIG="effects=;supersampling=$factor" LD_PRELOAD="$PRELOAD" timeout 60 "$SAME" >"$WORK/$name.log" 2>&1 || problems+="exit code $?; "
            kill "$small"
            break
        done
        grep -v '^vkPost' "$WORK/$name.log" >"$WORK/$name.txt"
        [ "$(wc -l <"$WORK/$name-real.txt")" -gt 60 ] || problems+="only $(wc -l <"$WORK/$name-real.txt") answers; "
        problems+="$(awk '
            function read(file, lines,   n) { n = 0; while ((getline lines[n + 1] < file) > 0) n++; return n }
            BEGIN {
                n = read(ARGV[1], real); m = read(ARGV[2], seen)
                if (n != m) printf "%d answers instead of %d; ", m, n
                for (i = 1; i <= n && i <= m; i++) {
                    k = split(real[i], x, /[ ,:]+/); l = split(seen[i], y, /[ ,:]+/); wrong = k != l
                    for (j = 1; j <= k && !wrong; j++)
                        if (x[j] != y[j] && (x[j] !~ /^-?[0-9]+$/ || y[j] !~ /^-?[0-9]+$/ || x[j] - y[j] > 3 || y[j] - x[j] > 3)) wrong = 1
                    if (wrong) printf "\"%s\" instead of \"%s\"; ", seen[i], real[i]
                }
            }' "$WORK/$name-real.txt" "$WORK/$name.txt")"
        finish_test "$name" "$problems"
    done
fi

# A game that resizes, moves, hides and opens its window again and goes to fullscreen and back, by chance: after every step the
# window must be as large on the screen as it should be, with the whole picture in it, and the mouse where the game thinks it is.
# (RANDOM_WINDOWS=<sequences for each factor>; fullscreen needs a window manager, and fixed windows have none here)
RANDOM_GAME="$BUILD_DIR/tests/vkpost-gl-random-windows-test"
if [ -x "$RANDOM_GAME" ]; then
    echo "== windows that change by chance"
    for kind in "2 0" "1.5 0" "3 0" "2 1" "1 0"; do
        read -r factor fixed <<<"$kind"
        name="random-windows-$factor$([ "$fixed" = 1 ] && echo -fixed)"
        problems=""
        : >"$WORK/$name.log"
        for seed in $(seq "${RANDOM_WINDOWS:-4}"); do
            WITH_MANAGER="$([ "$MANAGER" = 1 ] && echo 1)" SDL_VIDEODRIVER=x11 VKPOST_CONFIG="effects=cas;supersampling=$factor;osd=off" VKPOST_LOG_LEVEL=warn \
                LD_PRELOAD="$PRELOAD" timeout 300 "$RANDOM_GAME" "$seed" 25 "$factor" "$fixed" >"$WORK/$name-$seed.log" 2>&1 || problems+="sequence $seed (exit code $?); "
            cat "$WORK/$name-$seed.log" >>"$WORK/$name.log"
        done
        finish_test "$name" "$problems"
    done
fi

if command -v sway >/dev/null && command -v grim >/dev/null && command -v Xwayland >/dev/null; then
    echo "== Wayland sessions"
    RUNTIME="$WORK/runtime"
    mkdir -p "$RUNTIME"
    chmod 700 "$RUNTIME"
    printf 'output HEADLESS-1 resolution 1280x720\ndefault_border none\nxwayland force\n' >"$WORK/sway.conf"
    env -u DISPLAY XDG_RUNTIME_DIR="$RUNTIME" WLR_BACKENDS=headless WLR_LIBINPUT_NO_DEVICES=1 WLR_RENDERER=pixman sway -c "$WORK/sway.conf" >"$WORK/sway.log" 2>&1 &
    PIDS+=($!)
    BEFORE_SWAY="$(ls /tmp/.X11-unix)"
    sleep 4
    SOCKET="$(cd "$RUNTIME" && ls wayland-* 2>/dev/null | grep -v lock | head -n1)"
    # sway says which X display is its own to the programs that it starts
    env XDG_RUNTIME_DIR="$RUNTIME" SWAYSOCK="$(ls "$RUNTIME"/sway-ipc.*.sock 2>/dev/null | head -n1)" swaymsg -q exec "sh -c 'echo \$DISPLAY >$WORK/xwayland'"
    sleep 1
    XWAYLAND="$(cat "$WORK/xwayland" 2>/dev/null)"
    # wayland <name> <driver SDL is told> <driver it uses> <size>
    wayland() {
        local name="$1" told="$2" uses="$3" size="$4" problems=""
        (
            export XDG_RUNTIME_DIR="$RUNTIME" WAYLAND_DISPLAY="$SOCKET" DISPLAY="$XWAYLAND" XDG_SESSION_TYPE=wayland SDL_VIDEODRIVER="$told"
            start "$name" "effects=;supersampling=2"
            grim "$WORK/$name.png"
            kill "$GAME_PID"
        ) 2>/dev/null
        LOG="$WORK/$name.log"
        problems="$(expect driver "$uses")$(expect window "$size")$(expect wrong 0)"
        near "$(pixel "$WORK/$name.png" 1240 700)" 0,255,0 || problems+="lower right $(pixel "$WORK/$name.png" 1240 700); "
        if [ "$uses" = x11 ]; then near "$(pixel "$WORK/$name.png" 200 300)" "$GREY" || problems+="columns $(pixel "$WORK/$name.png" 200 300); "; fi
        finish_test "$name" "$problems"
    }
    if [ -n "$SOCKET" ] && [ -n "$XWAYLAND" ]; then
        wayland wayland-to-x11 "wayland,x11" x11 2560x1440
        wayland xwayland x11 x11 2560x1440
        # (it's told to use Wayland only: it does, without supersampling)
        wayland wayland-only wayland wayland 1280x720
        # a game that doesn't start with X11 gets Wayland the next time
        rm -rf "$XDG_CACHE_HOME/vkPost"
        mkdir -p "$XDG_CACHE_HOME/vkPost"
        echo >"$XDG_CACHE_HOME/vkPost/no-x11-$(basename "$GAME")"
        wayland wayland-after-a-failure "wayland,x11" wayland 1280x720
    else
        fail wayland "sway or Xwayland didn't start"
    fi
else
    echo "== skipping Wayland sessions (needs sway, grim and Xwayland)"
fi

echo
echo "$PASSED passed, $FAILED failed"
if [ "$FAILED" -gt 0 ]; then
    for name in "${FAILED_NAMES[@]}"; do
        echo "---- $name"
        tail -n 25 "$WORK/$name.log" 2>/dev/null
    done
    exit 1
fi
