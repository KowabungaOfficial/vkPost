#!/usr/bin/env bash
# Runs small Direct3D 9, 11 and 12 programs (tests/windows/dxtest.c) under Wine with DXVK and VKD3D-Proton, the way
# Proton runs Windows games, and checks what their window shows: without vkPost, with the layer (ENABLE_VKPOST=1), with
# the vkpost launcher (the layer and the OpenGL library in Wine), a screenshot, and the toggle key.
#
#   DXVK_DIR=<unpacked dxvk release> VKD3D_DIR=<unpacked vkd3d-proton release> tests/run-dx-tests.sh <build folder>
#
# Needs Wine (WINE=<wine binary>, default: wine), x86_64-w64-mingw32-gcc, Xvfb, xdotool, ImageMagick's import,
# python3 with PIL, and a Vulkan driver (lavapipe). The build folder's layer is registered for the tests only.
set -uo pipefail
# a crash in vkPost ends the program here, instead of being caught (tests/run-crash-tests.sh tests that)
export VKPOST_CRASH_GUARD=0

BUILD_DIR="$(realpath "${1:?usage: DXVK_DIR=... VKD3D_DIR=... $0 <build folder>}")"
SRC="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
DXVK_DIR="$(realpath "${DXVK_DIR:?set DXVK_DIR to an unpacked DXVK release}")"
VKD3D_DIR="$(realpath "${VKD3D_DIR:?set VKD3D_DIR to an unpacked VKD3D-Proton release}")"
WINE="${WINE:-wine}"
LAYER="$BUILD_DIR/src/libvkpost.so"
GL_LIBRARY="$BUILD_DIR/src/libvkpost-gl.so"
LAUNCHER="$BUILD_DIR/src/vkpost"

WORK="$(mktemp -d /tmp/vkpost-dx-tests-XXXXXX)"
XVFB_PID=""
PASSED=0
FAILED=0
cleanup() {
    WINEPREFIX="$WORK/prefix" "${WINE%wine*}wineserver" -k 2>/dev/null || WINEPREFIX="$WORK/prefix" wineserver -k 2>/dev/null
    [ -n "$XVFB_PID" ] && kill "$XVFB_PID" 2>/dev/null
    if [ "$FAILED" = 0 ]; then rm -rf "$WORK"; else echo "logs and screenshots are in $WORK (kept)"; fi
}
trap cleanup EXIT

pass() { echo "PASS  $1"; PASSED=$((PASSED + 1)); }
fail() {
    echo "FAIL  $1: $2"
    FAILED=$((FAILED + 1))
    [ -f "$WORK/$1.log" ] && { echo "---- last lines of $1.log"; tail -n 25 "$WORK/$1.log" | sed 's/^/    /'; }
}

# x,y of a PNG as r,g,b
pixel() {
    python3 -I -c 'import sys
from PIL import Image
image = Image.open(sys.argv[1]).convert("RGB")
print("%d,%d,%d" % image.getpixel((int(sys.argv[2]), int(sys.argv[3]))))' "$1" "$2" "$3" 2>/dev/null || echo "none"
}
# near <r,g,b> <r,g,b>: within 3 per channel
near() {
    local IFS=,
    local -a a=($1) b=($2)
    [ "${#a[@]}" = 3 ] && [ "${#b[@]}" = 3 ] || return 1
    for i in 0 1 2; do
        local d=$((a[i] - b[i]))
        [ "${d#-}" -le 3 ] || return 1
    done
}

ORIGINAL_TOP="204,51,51"
ORIGINAL_BOTTOM="51,51,204"
GRAY="effects=color;colorSaturation=0;osd=off"
GRAY_TOP="84,84,84"
GRAY_BOTTOM="62,62,62"

# the X server; Wine is told not to ask it for display modes, Xvfb's have a refresh rate of 0, which DXGI divides by
if [ -z "${DISPLAY:-}" ]; then
    for display in $(seq 90 120); do
        [ -e "/tmp/.X11-unix/X$display" ] && continue
        Xvfb ":$display" -noreset -screen 0 1280x1024x24 >/dev/null 2>&1 &
        XVFB_PID=$!
        export DISPLAY=":$display"
        break
    done
    for _ in $(seq 1 50); do xdpyinfo >/dev/null 2>&1 && break; sleep 0.1; done
fi

export WINEPREFIX="$WORK/prefix"
export WINEDEBUG=-all
export WINEDLLOVERRIDES="d3d9,d3d10core,d3d11,dxgi,d3d12,d3d12core=n;mscoree,mshtml="
export DXVK_LOG_LEVEL=warn
export VKD3D_DEBUG=warn
# Wine needs a runtime folder for its server (some versions crash without /run/user/<uid>)
export XDG_RUNTIME_DIR="$WORK/runtime"
mkdir -m 700 -p "$XDG_RUNTIME_DIR"

echo "== $("$WINE" --version 2>/dev/null), DXVK $(basename "$DXVK_DIR"), VKD3D-Proton $(basename "$VKD3D_DIR")"
x86_64-w64-mingw32-gcc -O2 -o "$WORK/dxtest.exe" "$SRC/tests/windows/dxtest.c" -ld3d9 -ld3d11 -ld3d12 -ldxgi -lopengl32 -lgdi32 ||
    { echo "can't build dxtest.exe"; exit 1; }
cp "$DXVK_DIR"/x64/{d3d9,d3d10core,d3d11,dxgi}.dll "$VKD3D_DIR"/x64/{d3d12,d3d12core}.dll "$WORK/" ||
    { echo "DXVK_DIR or VKD3D_DIR doesn't have the 64-bit DLLs"; exit 1; }
"$WINE" wineboot -i >"$WORK/wineboot.log" 2>&1 || { echo "wineboot failed:"; tail -n 20 "$WORK/wineboot.log"; exit 1; }
"$WINE" reg add 'HKCU\Software\Wine\X11 Driver' /v UseXRandR /d N /f >/dev/null 2>&1
"$WINE" reg add 'HKCU\Software\Wine\X11 Driver' /v UseXVidMode /d N /f >/dev/null 2>&1

mkdir -p "$WORK/data/vulkan/implicit_layer.d"
sed "s|\"library_path\": \"[^\"]*\"|\"library_path\": \"$LAYER\"|" "$BUILD_DIR/config/vkPost.json" \
    >"$WORK/data/vulkan/implicit_layer.d/vkPost.json"
export XDG_DATA_HOME="$WORK/data"
export HOME="$WORK/home" # no config of the user's
mkdir -p "$HOME"

# start <name> <api> [command prefix...]: starts dxtest.exe in the background (PID in $APP_PID), waits for 10 frames
start() {
    local name="$1" api="$2"
    shift 2
    (cd "$WORK" && timeout 300 "$@" "$WINE" dxtest.exe --api "$api" --frames "${FRAMES:-150}" --input "${INPUT:-0}" \
        --depth "${DEPTH:-0}") >"$WORK/$name.log" 2>&1 &
    APP_PID=$!
    for _ in $(seq 1 1200); do
        grep -q '10 frames drawn' "$WORK/$name.log" && { sleep 1; return 0; }
        kill -0 "$APP_PID" 2>/dev/null || return 1
        sleep 0.1
    done
    return 1
}
screenshot() {
    import -window root -crop 320x240+0+0 "$WORK/$1.png" 2>/dev/null
}
# finish <name>: waits for the program, checks that it ended well; problems go to $problems
finish() {
    wait "$APP_PID"
    local code=$?
    [ "$code" = 0 ] || problems+="exit code $code; "
    grep -q '^frames done' "$WORK/$1.log" || problems+="the program didn't finish; "
    grep -q 'vkPost err' "$WORK/$1.log" && problems+="$(grep -m1 'vkPost err' "$WORK/$1.log"); "
}
check_colors() {
    local name="$1" top="$2" bottom="$3" png="$WORK/$4.png"
    near "$(pixel "$png" 160 60)" "$top" || problems+="top is $(pixel "$png" 160 60), expected $top; "
    near "$(pixel "$png" 160 180)" "$bottom" || problems+="bottom is $(pixel "$png" 160 180), expected $bottom; "
}

for api in d3d9 d3d11 d3d12; do
    # without vkPost: shows that Wine, DXVK/VKD3D-Proton and the driver work
    name="$api-without"
    problems=""
    if start "$name" "$api" env; then screenshot "$name"; else problems+="no frames drawn; "; fi
    finish "$name"
    check_colors "$name" "$ORIGINAL_TOP" "$ORIGINAL_BOTTOM" "$name"
    grep -q 'vkPost' "$WORK/$name.log" && problems+="vkPost was loaded; "
    if [ -z "$problems" ]; then pass "$name"; else fail "$name" "$problems"; continue; fi

    # the layer, with ENABLE_VKPOST=1
    name="$api-layer"
    problems=""
    if start "$name" "$api" env ENABLE_VKPOST=1 VKPOST_LOG_LEVEL=info VKPOST_CONFIG="$GRAY"; then screenshot "$name"; else problems+="no frames drawn; "; fi
    finish "$name"
    grep -q '^vkPost info:  application: dxtest' "$WORK/$name.log" || problems+="the layer wasn't loaded; "
    check_colors "$name" "$GRAY_TOP" "$GRAY_BOTTOM" "$name"
    if [ -z "$problems" ]; then pass "$name"; else fail "$name" "$problems"; fi

    # the vkpost launcher: the layer, and the OpenGL library in every Wine process
    name="$api-launcher"
    problems=""
    if start "$name" "$api" env VKPOST_GL_LIBRARY="$GL_LIBRARY" VKPOST_LOG_LEVEL=info VKPOST_CONFIG="$GRAY" sh "$LAUNCHER"; then
        screenshot "$name"
    else
        problems+="no frames drawn; "
    fi
    finish "$name"
    grep -q '^vkPost info:  application: dxtest' "$WORK/$name.log" || problems+="the layer wasn't loaded; "
    check_colors "$name" "$GRAY_TOP" "$GRAY_BOTTOM" "$name"
    if [ -z "$problems" ]; then pass "$name"; else fail "$name" "$problems"; fi

    # a screenshot of the frame with the effects, as a PNG
    name="$api-screenshot"
    problems=""
    if start "$name" "$api" env ENABLE_VKPOST=1 VKPOST_CONFIG="$GRAY;screenshotAtFrame=20;screenshotDir=$WORK/$name"; then :; else problems+="no frames drawn; "; fi
    finish "$name"
    shot="$(ls "$WORK/$name"/*.png 2>/dev/null | head -n1)"
    if [ -z "$shot" ]; then
        problems+="no screenshot; "
    else
        near "$(pixel "$shot" 160 60)" "$GRAY_TOP" || problems+="the screenshot's top is $(pixel "$shot" 160 60); "
    fi
    if [ -z "$problems" ]; then pass "$name"; else fail "$name" "$problems"; fi
done

# a game that clears its depth buffer after it drew the scene (0.25) and then draws a weapon: the effects see the scene's
# depth, or the weapon's (1.0) without depthBeforeClear
for api in d3d9 d3d11 d3d12; do
    for variant in "|64,64,64" "-off|255,255,255"; do
        name="$api-depth${variant%%|*}"
        problems=""
        depth_config="effects=depth;depth=$SRC/tests/shaders/Depth.fx;depthCapture=on;osd=off"
        [ "$name" = "$api-depth-off" ] && depth_config+=";depthBeforeClear=off"
        if DEPTH=1 start "$name" "$api" env ENABLE_VKPOST=1 VKPOST_LOG_LEVEL=info VKPOST_CONFIG="$depth_config"; then
            sleep 1
            screenshot "$name"
        else
            problems+="no frames drawn; "
        fi
        finish "$name"
        check_colors "$name" "${variant#*|}" "${variant#*|}" "$name"
        if [ -z "$problems" ]; then pass "$name"; else fail "$name" "$problems"; fi
    done
done

# the toggle key in a DXVK game: X11 keys through Wine's window
name="d3d11-toggle-key"
problems=""
if FRAMES=400 start "$name" d3d11 env ENABLE_VKPOST=1 VKPOST_LOG_LEVEL=info VKPOST_CONFIG="$GRAY;toggleKey=F8"; then
    # vkPost looks at the keyboard once per frame: hold the key for a while, like a person does (a frame on lavapipe
    # can take longer than xdotool's 12 ms key press)
    press() { xdotool keydown F8; sleep 0.4; xdotool keyup F8; sleep 1.5; }
    screenshot "$name-on"
    press
    screenshot "$name-off"
    press
    screenshot "$name-on-again"
else
    problems+="no frames drawn; "
fi
finish "$name"
check_colors "$name" "$GRAY_TOP" "$GRAY_BOTTOM" "$name-on"
check_colors "$name" "$ORIGINAL_TOP" "$ORIGINAL_BOTTOM" "$name-off"
check_colors "$name" "$GRAY_TOP" "$GRAY_BOTTOM" "$name-on-again"
if [ -z "$problems" ]; then pass "$name"; else fail "$name" "$problems"; fi

# the settings menu's keys and clicks don't reach the game while it is open, other keys do, and all of them after it
name="d3d11-menu-input"
problems=""
# input <expected> <what>: what the program got since the last call
SEEN=0
input() {
    sleep 0.7
    local got
    got="$(sed "s/\r//" "$WORK/$name.log" | grep '^input: ' | tail -n "+$((SEEN + 1))" | sed 's/^input: //' | paste -sd, -)"
    SEEN="$(grep -c '^input: ' "$WORK/$name.log")"
    [ "$got" = "$1" ] || problems+="$2: the program got \"$got\", expected \"$1\"; "
}
press() { xdotool keydown "$1"; sleep 0.4; xdotool keyup "$1"; sleep 0.2; }
if FRAMES=1500 INPUT=1 start "$name" d3d11 env ENABLE_VKPOST=1 VKPOST_LOG_LEVEL=info VKPOST_CONFIG="effects=cas"; then
    xdotool mousemove 200 200 click 1
    sleep 0.5
    SEEN="$(grep -c '^input: ' "$WORK/$name.log")"
    press Down
    xdotool click 1
    input "key 28 down,key 28 up,click" "without the menu"
    press End
    grep -q 'settings menu opened' "$WORK/$name.log" || problems+="End didn't open the menu; "
    sleep 0.7
    SEEN="$(grep -c '^input: ' "$WORK/$name.log")"
    press Down
    press Return
    xdotool click 1
    xdotool click 5
    input "" "with the menu"
    press w
    input "key 57 down,key 57 up" "another key with the menu"
    # a key that is let go of while one of the menu's keys is down must not stay down for the game
    xdotool keydown w
    sleep 0.3
    xdotool keydown Down
    sleep 0.3
    xdotool keyup w
    sleep 0.3
    xdotool keyup Down
    input "key 57 down,key 57 up" "another key and one of the menu's"
    press End
    grep -q 'settings menu closed' "$WORK/$name.log" || problems+="End didn't close the menu; "
    sleep 0.7
    SEEN="$(grep -c '^input: ' "$WORK/$name.log")"
    press Down
    xdotool click 1
    input "key 28 down,key 28 up,click" "after the menu"
    grep -q '^input: lost the focus' "$WORK/$name.log" && problems+="the program lost the focus; "
else
    problems+="no frames drawn; "
fi
kill "$APP_PID" 2>/dev/null
wait "$APP_PID" 2>/dev/null
grep -q 'vkPost err' "$WORK/$name.log" && problems+="$(grep -m1 'vkPost err' "$WORK/$name.log"); "
if [ -z "$problems" ]; then pass "$name"; else fail "$name" "$problems"; fi

# a program that ends while another thread draws: Wine ends the threads first, and kills a program (137) that takes longer
# than half a second then, so vkPost mustn't wait for frames that never finish. With a busy processor, which leaves them behind
BUSY=()
for _ in $(seq $(($(nproc) + 1))); do
    timeout 300 sh -c 'while :; do :; done' &
    BUSY+=($!)
done
# <api>: ends the program 12 times, how often Wine killed it is in KILLED
end_programs() {
    KILLED=0
    for n in $(seq 12); do
        (cd "$WORK" && exec env ENABLE_VKPOST=1 VKPOST_LOG_LEVEL=info VKPOST_CONFIG="effects=cas:smaa:taa;taaMode=off" \
            timeout 60 "$WINE" dxtest.exe --api "$1" --frames 1000000 --exit $((1200 + n * 80))) >>"$WORK/$name.log" 2>&1
        [ $? = 137 ] && KILLED=$((KILLED + 1))
    done
}
for api in d3d11 d3d12; do
    name="$api-exit"
    : >"$WORK/$name.log"
    # the half second can be over without any waiting on a processor as busy as this, without vkPost, too (1 in 30 or so), and
    # more often for a moment on a machine that others use: so it's asked again. When vkPost does wait, it's 3 in 4
    end_programs "$api"
    if [ "$KILLED" -gt 2 ]; then
        echo "      $name: Wine had to kill $KILLED of 12, once more"
        end_programs "$api"
    fi
    problems=""
    [ "$KILLED" -le 2 ] || problems+="Wine had to kill $KILLED of 12, twice; "
    [ "$(tr -d '\r' <"$WORK/$name.log" | grep -ac '^exit')" -ge 9 ] || problems+="the programs didn't get to their end; "
    grep -qa 'vkPost err' "$WORK/$name.log" && problems+="$(grep -am1 'vkPost err' "$WORK/$name.log"); "
    if [ -z "$problems" ]; then pass "$name"; else fail "$name" "$problems"; fi
done
kill "${BUSY[@]}" 2>/dev/null

echo "$PASSED passed, $FAILED failed"
[ "$FAILED" = 0 ]
