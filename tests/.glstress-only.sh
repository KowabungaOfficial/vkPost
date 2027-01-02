#!/usr/bin/env bash
# Tests of vkPost's OpenGL version: runs tests/gl/gl_test_app.c (GLX and EGL, core and compatibility profiles, OpenGL ES
# 3.2, linked and looked up with dlsym like SDL) with libvkpost-gl.so under Xvfb and checks what the window shows, that the
# program's OpenGL state survives every swap, and that vkPost causes no OpenGL errors (debug contexts).
#
# usage: tests/run-gl-tests.sh [build-dir]   (configured with -Dtests=true)
#
# needs: Xvfb (if DISPLAY is not set), xdotool and ImageMagick
# optional: sway, wtype and grim for native Wayland (SDL); Mesa's Zink and vkcube for the vkpost launcher's Vulkan side;
#           RESHADE_SHADERS=/path/to/reshade-shaders[:/path/to/more-shaders] runs every .fx file as an effect, in
#           desktop OpenGL and in OpenGL ES;
#           SANITIZER_PRELOAD=libasan.so:libubsan.so for a sanitizer build of the library

set -u
# a crash in vkPost ends the program here, instead of being caught (tests/run-crash-tests.sh tests that)
export VKPOST_CRASH_GUARD=0

SRC_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="$(cd "${1:-$SRC_DIR/build}" && pwd)"
LIB="$BUILD_DIR/src/libvkpost-gl.so"
APP="$BUILD_DIR/tests/vkpost-gl-test-app"
SDL_APP="$BUILD_DIR/tests/vkpost-gl-sdl-test"
STRESS_APP="$BUILD_DIR/tests/vkpost-gl-stress-test"
LAUNCHER="$BUILD_DIR/src/vkpost"

for file in "$LIB" "$APP" "$LAUNCHER"; do
    if [ ! -f "$file" ]; then
        echo "$file not found: build with -Dtests=true first" >&2
        exit 2
    fi
done

WORK="$(mktemp -d /tmp/vkpost-gl-tests-XXXXXX)"
XVFB_PID=""
cleanup() {
    [ -n "$XVFB_PID" ] && kill "$XVFB_PID" 2>/dev/null
    if [ "${FAILED:-0}" = 0 ]; then
        rm -rf "$WORK"
    else
        echo "logs and screenshots are in $WORK (kept)"
    fi
}
trap cleanup EXIT

if [ -z "${DISPLAY:-}" ]; then
    for n in $(seq 80 89); do
        if [ ! -e "/tmp/.X11-unix/X$n" ]; then
            Xvfb ":$n" -noreset -screen 0 1280x1024x24 >/dev/null 2>&1 &
            XVFB_PID=$!
            export DISPLAY=":$n"
            sleep 2
            break
        fi
    done
fi

export VKPOST_LOG_LEVEL=info
export VKPOST_CONFIG_FILE="$WORK/vkPost.conf"
: >"$VKPOST_CONFIG_FILE"
PRELOAD="${SANITIZER_PRELOAD:+$SANITIZER_PRELOAD:}$LIB"

PASSED=0
FAILED=0
FAILED_NAMES=()

pass() {
    echo "PASS  $1"
    PASSED=$((PASSED + 1))
}

fail() {
    echo "FAIL  $1: $2"
    FAILED=$((FAILED + 1))
    FAILED_NAMES+=("$1")
}

# shot <name of the window or program> <file>: without a window "import" waits for a click on one, for ever
shot() {
    local id
    id="$(xdotool search --name --class "$1" 2>/dev/null | head -n1)"
    [ -n "$id" ] && timeout 30 import -window "$id" "$2" 2>/dev/null
}

# whether librashader is installed, for the RetroArch shader tests; LIBRASHADER_REQUIRED=1 fails them without it
librashader_installed() {
    local dir
    for dir in ${LD_LIBRARY_PATH:+${LD_LIBRARY_PATH//:/ }}; do
        ls "$dir"/librashader.so* >/dev/null 2>&1 && return 0
    done
    ldconfig -p 2>/dev/null | grep -q 'librashader\.so'
}

# within 3 of each component: "r,g,b" "r,g,b"
color_near() {
    awk -v a="$1" -v b="$2" 'BEGIN { split(a, x, ","); split(b, y, ","); for (i = 1; i <= 3; i++) { d = x[i] - y[i]; if (d < -3 || d > 3) exit 1 } exit 0 }'
}

# the common checks of a run: exit code, state, errors, sanitizers, an expected log message, unexpected vkPost errors
check_run() {
    local name="$1" code="$2" log="$3" expected="${4:-}"
    local problems=""
    [ "$code" -eq 0 ] || problems+="exit code $code; "
    grep -q '^state ok' "$log" || problems+="$(grep -m1 '^state' "$log" || echo 'no state report'); "
    grep -q '^gl errors: 0' "$log" || problems+="OpenGL errors after the swaps; "
    grep -q 'GL DEBUG ERROR' "$log" && problems+="$(grep -m1 'GL DEBUG ERROR' "$log"); "
    grep -qE 'ERROR: AddressSanitizer|runtime error:' "$log" && problems+="sanitizer report; "
    if [ -n "$expected" ]; then
        grep -q "$expected" "$log" || problems+="expected log message missing: $expected; "
    elif grep -q 'vkPost err' "$log"; then
        problems+="$(grep -m1 'vkPost err' "$log"); "
    fi
    echo "$problems"
}
SHADERS="$SRC_DIR/tests/shaders"
# depth format, reused names) with a square depth-only one bound last, like a shadow map; depth capture has to find the
# right one in each thread (Depth.fx shows it: 64 at the top, 191 at the bottom). With --resize the windows go down to
# 1x1, with --context-churn one thread destroys its context and makes a new one every 30 frames.
stress() {
    local name="$1" config="$2" check_depth="$3"
    shift 3
    local log="$WORK/$name.log" problems=""
    VKPOST_CONFIG="$config" LD_PRELOAD="$PRELOAD" timeout 600 "$STRESS_APP" --debug "$@" >"$log" 2>&1
    local code=$?
    [ "$code" -eq 0 ] || problems+="exit code $code; "
    grep -q '^done' "$log" || problems+="$(grep -m1 'FAILED\|GL DEBUG ERROR\|OpenGL error' "$log" || echo 'not done'); "
    grep -qE 'ERROR: AddressSanitizer|runtime error:' "$log" && problems+="sanitizer report; "
    # (the command flood asks for a preset that isn't there and sets values that aren't ones on purpose)
    local expected='no preset nope\|set: .*: not a number'
    grep 'vkPost err' "$log" | grep -qv "$expected" && problems+="$(grep 'vkPost err' "$log" | grep -m1 -v "$expected"); "
    if [ "$check_depth" = depth ]; then
        local thread top bottom
        for thread in $(awk '/^thread [0-9]+ frames/ { print $2 }' "$log"); do
            top="$(awk -v t="$thread" '$1 == "thread" && $2 == t && $4 == "top" { print $5 }' "$log")"
            bottom="$(awk -v t="$thread" '$1 == "thread" && $2 == t && $4 == "bottom" { print $5 }' "$log")"
            [ -z "$top" ] && continue # its window changed size at the end
            # a 1x1 window has one pixel, at the top
            if [ "$top" = "$bottom" ]; then
                color_near "$top" "64,64,64" || problems+="thread $thread: $top; "
            else
                color_near "$top" "64,64,64" && color_near "$bottom" "191,191,191" || problems+="thread $thread: $top $bottom; "
            fi
        done
    fi
    if [ -z "$problems" ]; then pass "$name"; else fail "$name" "$problems"; fi
}
if [ -x "$STRESS_APP" ]; then
    STRESS_DEPTH="effects=smaa:cas:depth;depth=$SHADERS/Depth.fx;depthCapture=on;smaaEdgeDetection=depth;osd=off"
    for profile in core es; do
        stress "stress-$profile" "$STRESS_DEPTH" depth --threads 6 --frames 60 --profile "$profile" --churn
        stress "stress-$profile-resize-contexts" "$STRESS_DEPTH" depth --threads 6 --frames 60 --profile "$profile" --churn \
            --resize --context-churn
        stress "stress-$profile-compute-timings" "effects=store:grain:rcas:vignette:deband;store=Store@$SHADERS/Compute.fx;showTimings=on" \
            "" --threads 4 --frames 60 --profile "$profile" --resize --context-churn
        # frames between the game's, upscaling and supersampling (each size of a window has its shaders compiled: few frames)
        for extra in "frameGeneration=3" "frameGeneration=adaptive" "bfi=on;bfiFrames=2" "crtBeam=on"; do
            stress "stress-$profile-${extra%%[=;]*}-${extra##*=}" "effects=color;osd=off;$extra;upscale=fsr;renderScale=0.5" \
                "" --threads 3 --frames 40 --profile "$profile" --resize --context-churn
        done
        stress "stress-$profile-generated-hud-supersampling" "effects=color:hud;osd=off;frameGeneration=on;supersampling=1.5" \
            "" --threads 3 --frames 40 --profile "$profile" --resize --context-churn
    done
    # commands from outside to the threads' process while they draw: every command, also unknown presets and nonsense
    export XDG_CACHE_HOME="$WORK/stress-cache"
    printf 'effects = cas:color\nupscale = fsr\nrenderScale = 0.5\n[a]\neffects = smaa:grain\n[b]\neffects = none\n' >"$WORK/stress.conf"
    touch "$WORK/stress-flooding"
    (
        i=0
        commands=("toggle" "preset next" "split" "timings" "reload" "preset a" "preset nope" "screenshot" "on" "preset b" "dance"
            "set bfi=on" "set upscale=nis" "set frameGeneration=on" "set bfi=off" "set upscaleSharpness=1" "set frameGeneration=adaptive" "set upscale=off"
            "set crtBeam=on" "set upscale=sharp" "unset crtBeam frameGeneration bfi" "set frameGeneration=4" "set fpsLimitBackground=200"
            "menu" "set casSharpness=0.9 colorSaturation=nan" "set effects=grain:color" "save" "reset" "set casSharpness=1e309" "menu off")
        while [ -e "$WORK/stress-flooding" ]; do
            for folder in "$XDG_CACHE_HOME"/vkPost/control/*/commands; do
                [ -d "$folder" ] || continue
                printf '%s\n' "${commands[$((i % ${#commands[@]}))]}" >"$folder/.f" && mv -f "$folder/.f" "$folder/$(date +%s%N)-$i"
                i=$((i + 1))
            done
            sleep 0.02
        done
    ) &
    flooder=$!
    VKPOST_CONFIG_FILE="$WORK/stress.conf" VKPOST_LOG_LEVEL=info stress "stress-commands" "screenshotDir=$WORK/stress-shots" "" \
        --threads 3 --frames 120 --resize
    rm -f "$WORK/stress-flooding"
    wait "$flooder" 2>/dev/null
    grep -q 'vkPost info:  command: preset a' "$WORK/stress-commands.log" || fail stress-commands-taken "no commands in the log"
    [ -z "$(ls -A "$XDG_CACHE_HOME/vkPost/control" 2>/dev/null)" ] || fail stress-commands-folder "the control folder is still there"
    export XDG_CACHE_HOME="$WORK/cache"
fi; echo "$PASSED passed, $FAILED failed"
