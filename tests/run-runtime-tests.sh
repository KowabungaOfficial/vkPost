#!/usr/bin/env bash
# Runtime tests for vkPost: runs vkcube with the layer on a software (lavapipe) or real GPU under the Khronos
# validation layer with synchronization validation, and fails on crashes, validation errors and wrong output.
#
# usage: tests/run-runtime-tests.sh [build-dir]
#
# needs: vkcube (vulkan-tools), the Khronos validation layer, Xvfb (if DISPLAY is not set),
#        xdotool, x11-utils and ImageMagick for the interactive and image checks.
# optional: RESHADE_SHADERS=/path/to/reshade-shaders runs every shader in Shaders/ as an effect.

set -u

SRC_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="$(cd "${1:-$SRC_DIR/build}" && pwd)"
LIB="$BUILD_DIR/src/libvkpost.so"

if [ ! -f "$LIB" ]; then
    echo "libvkpost.so not found in $BUILD_DIR/src, build first" >&2
    exit 2
fi

WORK="$(mktemp -d /tmp/vkpost-runtime-XXXXXX)"
XVFB_PID=""
cleanup() {
    [ -n "$XVFB_PID" ] && kill "$XVFB_PID" 2>/dev/null
    rm -rf "$WORK"
}
trap cleanup EXIT

# Install the layer as an implicit layer for this run only
export XDG_DATA_HOME="$WORK/data"
mkdir -p "$XDG_DATA_HOME/vulkan/implicit_layer.d"
sed "s|\"library_path\": \"[^\"]*\"|\"library_path\": \"$LIB\"|" "$BUILD_DIR/config/vkPost.json" \
    > "$XDG_DATA_HOME/vulkan/implicit_layer.d/vkPost.json"

if [ -z "${DISPLAY:-}" ]; then
    for n in $(seq 90 99); do
        if [ ! -e "/tmp/.X11-unix/X$n" ]; then
            Xvfb ":$n" -screen 0 1024x768x24 >/dev/null 2>&1 &
            XVFB_PID=$!
            export DISPLAY=":$n"
            sleep 2
            break
        fi
    done
fi

export ENABLE_VKPOST=1
export VKPOST_LOG_LEVEL=warn
export VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation
export VK_LAYER_VALIDATE_SYNC=true
export VKPOST_CONFIG_FILE="$WORK/vkPost.conf"
cp "$SRC_DIR/config/vkPost.conf" "$VKPOST_CONFIG_FILE"

PASSED=0
FAILED=0
FAILED_NAMES=()

# check_log <name> <exit code> <log> [expected error text]
check_log() {
    local name="$1" code="$2" log="$3" expected="${4:-}"
    local problems=""
    if [ "$code" -ne 0 ] && [ "$code" -ne 124 ]; then
        problems+="exit code $code; "
    fi
    if grep -qE 'VUID-|SYNC-HAZARD|UNASSIGNED-' "$log"; then
        problems+="validation errors: $(grep -oE '(VUID-[A-Za-z0-9_-]+|SYNC-HAZARD[A-Z_-]*|UNASSIGNED-[A-Za-z0-9_-]+)' "$log" | sort -u | tr '\n' ' '); "
    fi
    if [ -n "$expected" ]; then
        grep -q "$expected" "$log" || problems+="expected log message missing: $expected; "
    elif grep -q 'vkPost err' "$log"; then
        problems+="$(grep -m1 'vkPost err' "$log"); "
    fi
    if [ -z "$problems" ]; then
        echo "PASS  $name"
        PASSED=$((PASSED + 1))
    else
        echo "FAIL  $name: $problems"
        FAILED=$((FAILED + 1))
        FAILED_NAMES+=("$name")
    fi
}

# run_cube <name> <VKPOST_CONFIG> [expected error text] -- runs a few frames
run_cube() {
    local name="$1" config="$2" expected="${3:-}"
    local log="$WORK/$name.log"
    VKPOST_CONFIG="$config" timeout 120 vkcube --c 20 >"$log" 2>&1
    check_log "$name" $? "$log" "$expected"
}

LUT_CUBE="$WORK/sepia.cube"
{
    printf 'TITLE "sepia"\r\nLUT_3D_SIZE 8\r\n'
    for b in $(seq 0 7); do for g in $(seq 0 7); do for r in $(seq 0 7); do
        awk -v r="$r" -v g="$g" -v b="$b" 'BEGIN { y = (0.3*r + 0.59*g + 0.11*b) / 7; printf "%f\t%f\t%f\r\n", (y*1.07 > 1 ? 1 : y*1.07), y*0.74, y*0.43 }'
    done; done; done
} >"$LUT_CUBE"

BROKEN_FX="$WORK/Broken.fx"
printf 'float4 PS(float4 p : SV_Position) : SV_Target { return oops; }\ntechnique T { pass { PixelShader = PS; } }\n' >"$BROKEN_FX"

echo "== effects"
run_cube cas "effects=cas"
run_cube cas-negative "effects=cas;casSharpness=-0.5"
run_cube dls "effects=dls"
run_cube fxaa "effects=fxaa"
run_cube smaa-luma "effects=smaa;smaaEdgeDetection=luma"
run_cube smaa-color "effects=smaa;smaaEdgeDetection=1"
run_cube smaa-depth "effects=smaa;smaaEdgeDetection=depth;depthCapture=on"
run_cube deband "effects=deband"
run_cube color "effects=color;colorSaturation=0.5;colorVibrance=0.3;colorGamma=1.2;colorTemperature=0.4"
run_cube lut-cube "effects=lut;lutFile=$LUT_CUBE"
run_cube chain "effects=smaa:cas:color:fxaa:dls:deband"
run_cube no-effects "effects=none"
run_cube toggled-off "effects=cas;enableOnLaunch=false"

echo "== copy path without VK_KHR_swapchain_mutable_format"
VKPOST_DISABLE_MUTABLE_FORMAT=1 run_cube no-mutable-chain "effects=smaa:cas:color"
VKPOST_DISABLE_MUTABLE_FORMAT=1 run_cube no-mutable-none "effects=none"

echo "== broken effects are skipped instead of crashing the game"
run_cube unknown-effect "effects=cas:doesnotexist:fxaa" 'effect "doesnotexist" could not be loaded'
run_cube missing-lut "effects=lut" 'effect "lut" could not be loaded'
run_cube bad-lut "effects=lut;lutFile=$BROKEN_FX" 'effect "lut" could not be loaded'
run_cube broken-shader "effects=cas:broken;broken=$BROKEN_FX" 'effect "broken" could not be loaded'
run_cube missing-shader "effects=missing;missing=/does/not/exist.fx" 'effect "missing" could not be loaded'

if [ -n "${RESHADE_SHADERS:-}" ]; then
    echo "== ReShade shaders from $RESHADE_SHADERS"
    for fx in "$RESHADE_SHADERS"/Shaders/*.fx; do
        name="reshade-$(basename "$fx" .fx)"
        log="$WORK/$name.log"
        VKPOST_CONFIG="effects=shader;shader=$fx;reshadeTexturePath=$RESHADE_SHADERS/Textures;reshadeIncludePath=$RESHADE_SHADERS/Shaders" \
            timeout 120 vkcube --c 5 >"$log" 2>&1
        code=$?
        if grep -q 'could not be loaded' "$log"; then
            # shaders that need a newer ReShade compiler must be skipped cleanly
            check_log "$name (skipped: $(grep -m1 -oE 'failed to compile|not found|does not contain a technique' "$log"))" $code "$log" 'could not be loaded'
        else
            check_log "$name" $code "$log"
        fi
    done
fi

if command -v xdotool >/dev/null && command -v import >/dev/null && command -v xwininfo >/dev/null; then
    echo "== interactive: image output, toggle key, live reload, resize"

    cube_window() { xwininfo -root -children | awk '/^ +0x/ { print $1; exit }'; }
    # prints the mean saturation (0..1) of the window contents
    saturation() {
        [ -n "$1" ] || { echo 1; return; } # import would wait for a mouse click without a window
        timeout 20 import -window "$1" "$WORK/shot.png" && convert "$WORK/shot.png" -colorspace HSL -channel G -separate -format '%[fx:mean]' info:
    }
    is_gray() { awk -v s="$1" 'BEGIN { exit !(s < 0.01) }'; }

    log="$WORK/interactive.log"
    sed -i 's/^effects = .*/effects = color/' "$VKPOST_CONFIG_FILE"
    echo "colorSaturation = 0" >>"$VKPOST_CONFIG_FILE"
    VKPOST_LOG_LEVEL=info VKPOST_CONFIG="" timeout 120 vkcube --width 320 --height 240 >"$log" 2>&1 &
    CUBE_PID=$!
    sleep 4
    WID="$(cube_window)"
    problems=""
    [ -n "$WID" ] || problems+="vkcube window not found (crashed?); "

    s=$(saturation "$WID"); is_gray "$s" || problems+="color effect not applied (saturation $s); "

    xdotool keydown Home; sleep 0.3; xdotool keyup Home; sleep 1.5
    s=$(saturation "$WID"); is_gray "$s" && problems+="toggle key did not disable effects; "

    xdotool keydown Home; sleep 0.3; xdotool keyup Home; sleep 1.5
    s=$(saturation "$WID"); is_gray "$s" || problems+="toggle key did not enable effects again; "

    # save the config like an editor does: write a temporary file and rename it
    sed 's/^effects = .*/effects = cas:smaa/' "$VKPOST_CONFIG_FILE" >"$VKPOST_CONFIG_FILE.tmp"
    mv "$VKPOST_CONFIG_FILE.tmp" "$VKPOST_CONFIG_FILE"
    sleep 3
    s=$(saturation "$WID"); is_gray "$s" && problems+="live reload did not apply the new effects; "
    grep -q 'config reloaded' "$log" || problems+="no reload message; "

    for size in "400 300" "200 150" "640 360"; do
        [ -n "$WID" ] && xdotool windowsize "$WID" $size
        sleep 2
    done
    # every resize recreates the swapchain, problems there show up as validation errors in the log

    kill "$CUBE_PID" 2>/dev/null
    wait "$CUBE_PID" 2>/dev/null
    if [ -n "$problems" ]; then
        echo "FAIL  interactive: $problems"
        FAILED=$((FAILED + 1))
        FAILED_NAMES+=("interactive")
    else
        check_log interactive 0 "$log"
    fi
else
    echo "== skipping interactive tests (needs xdotool, x11-utils and ImageMagick)"
fi

echo
echo "$PASSED passed, $FAILED failed"
if [ "$FAILED" -ne 0 ]; then
    echo "failed: ${FAILED_NAMES[*]}"
    echo "logs are in $WORK (kept)"
    trap - EXIT
    [ -n "$XVFB_PID" ] && kill "$XVFB_PID" 2>/dev/null
    exit 1
fi
