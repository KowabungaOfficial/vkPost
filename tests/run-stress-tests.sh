#!/usr/bin/env bash
# Headless stress tests (tests/stress_test.cpp) under the Khronos validation layer with synchronization validation.
# Needs a Vulkan driver with VK_EXT_headless_surface (e.g. Mesa's lavapipe) and the validation layer.
#
# usage: tests/run-stress-tests.sh [build-dir]
#   SANITIZER_PRELOAD=/path/libasan.so:/path/libubsan.so  for a build with -Db_sanitize=address,undefined

set -u

SRC_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="$(cd "${1:-$SRC_DIR/build}" && pwd)"
LIB="$BUILD_DIR/src/libvkpost.so"
TEST="$BUILD_DIR/tests/vkpost-stress-test"

for f in "$LIB" "$TEST"; do
    [ -f "$f" ] || { echo "$f not found, build with -Dtests=true first" >&2; exit 2; }
done

WORK="$(mktemp -d /tmp/vkpost-stress-XXXXXX)"
trap 'rm -rf "$WORK"' EXIT

export XDG_DATA_HOME="$WORK/data"
export XDG_CONFIG_HOME="$WORK/config"
mkdir -p "$XDG_DATA_HOME/vulkan/implicit_layer.d" "$XDG_CONFIG_HOME"
sed "s|\"library_path\": \"[^\"]*\"|\"library_path\": \"$LIB\"|" "$BUILD_DIR/config/vkPost.json" \
    >"$XDG_DATA_HOME/vulkan/implicit_layer.d/vkPost.json"

export ENABLE_VKPOST=1
export VKPOST_LOG_LEVEL=warn
export VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation
export VK_LAYER_VALIDATE_SYNC=true
export VKPOST_CONFIG_FILE="$WORK/vkPost.conf"
export ASAN_OPTIONS="${ASAN_OPTIONS:-detect_leaks=0:halt_on_error=1}"
export UBSAN_OPTIONS="${UBSAN_OPTIONS:-print_stacktrace=1:halt_on_error=1}"

LUT="$WORK/identity.cube"
{
    echo "LUT_3D_SIZE 2"
    for b in 0 1; do for g in 0 1; do for r in 0 1; do echo "$r $g $b"; done; done; done
} >"$LUT"

PASSED=0
FAILED=0
FAILED_NAMES=()

# run <name> <config> <scenario> [args...]
run() {
    local name="$1" config="$2"
    shift 2
    local log="$WORK/$name.log"
    printf 'effects = cas\nlutFile = %s\n' "$LUT" >"$VKPOST_CONFIG_FILE"
    VKPOST_CONFIG="$config;lutFile=$LUT" LD_PRELOAD="${SANITIZER_PRELOAD:-}" timeout 300 "$TEST" "$@" >"$log" 2>&1
    local code=$? problems=""
    [ "$code" -eq 0 ] || problems+="exit code $code; "
    if grep -qE 'VUID-|SYNC-HAZARD|UNASSIGNED-' "$log"; then
        problems+="validation errors: $(grep -oE '(VUID-[A-Za-z0-9_-]+|SYNC-HAZARD[A-Z_-]*|UNASSIGNED-[A-Za-z0-9_-]+)' "$log" | sort -u | tr '\n' ' '); "
    fi
    grep -qE 'ERROR: (AddressSanitizer|LeakSanitizer)|runtime error:' "$log" && problems+="sanitizer report; "
    grep -q 'vkPost err' "$log" && problems+="$(grep -m1 'vkPost err' "$log"); "
    grep -q 'FAILED' "$log" && problems+="$(grep -m1 'FAILED' "$log"); "
    if [ -z "$problems" ]; then
        echo "PASS  $name"
        PASSED=$((PASSED + 1))
    else
        echo "FAIL  $name: $problems"
        sed 's/^/      /' "$log" | grep -E 'ERROR|runtime error|VUID|SYNC-HAZARD|FAILED|vkPost err|#[0-9] ' | head -20
        FAILED=$((FAILED + 1))
        FAILED_NAMES+=("$name")
    fi
}

for chain in "cas" "smaa:cas:color" "none"; do
    tag="${chain//:/-}"
    run "frames-$tag" "effects=$chain" frames 120
    run "features2-$tag" "effects=$chain" features2
    run "resize-$tag" "effects=$chain" resize
    run "multi-$tag" "effects=$chain" multi
    run "threads-$tag" "effects=$chain" threads
    # destroying a device with a live swapchain is invalid usage the validation layer reports, run it without
    VK_INSTANCE_LAYERS="" run "leak-$tag" "effects=$chain" leak
    run "images-$tag" "effects=$chain" images
    run "devices-$tag" "effects=$chain" devices
done
run "frames-long-chain" "effects=cas:smaa:fxaa:dls:deband:color:lut:cas:smaa:fxaa:dls:deband:color:lut:cas:color" frames 60
VKPOST_DISABLE_MUTABLE_FORMAT=1 run "resize-no-mutable" "effects=smaa:cas" resize
VKPOST_DISABLE_MUTABLE_FORMAT=1 run "multi-no-mutable" "effects=color" multi
# the reload test rewrites VKPOST_CONFIG_FILE itself while presenting
run "reload" "" reload

# on-screen messages, the before/after view and screenshots on every frame, through resizes and odd sizes
OVERLAY="osdOnLaunch=on;osdDuration=600;splitViewOnLaunch=on;screenshotDir=$WORK/shots;screenshotOriginal=on"
run "overlay-frames" "effects=color;$OVERLAY;screenshotAtFrame=3:50" frames 60
run "overlay-resize" "effects=smaa:color;$OVERLAY;screenshotAtFrame=1:2:9:20:33:47:60:75" resize
run "overlay-multi" "effects=cas;$OVERLAY;screenshotAtFrame=5:6:7" multi
run "overlay-threads" "effects=cas;$OVERLAY;screenshotAtFrame=10:40:70" threads
VKPOST_DISABLE_MUTABLE_FORMAT=1 run "overlay-no-mutable" "effects=color;$OVERLAY;screenshotAtFrame=4" frames 10
run "overlay-formats" "effects=color;$OVERLAY;screenshotAtFrame=2:6:10:14:18:22:26:30:34:38" formats
run "overlay-osd-positions" "effects=cas;osdOnLaunch=on;osdPosition=bottom-right;osdScale=7" resize
shots=$(find "$WORK/shots" -name '*.png' 2>/dev/null | wc -l)
if [ "$shots" -ge 10 ] && ! find "$WORK/shots" -name '*.tmp' | grep -q .; then
    echo "PASS  screenshots ($shots PNG files)"
    PASSED=$((PASSED + 1))
else
    echo "FAIL  screenshots: only $shots PNG files"
    FAILED=$((FAILED + 1))
    FAILED_NAMES+=("screenshots")
fi
if command -v identify >/dev/null; then
    bad=0
    for png in "$WORK"/shots/*.png; do
        identify "$png" >/dev/null 2>&1 || { echo "      broken PNG: $png"; bad=$((bad + 1)); }
    done
    [ "$bad" -eq 0 ] && { echo "PASS  screenshots are valid PNG files"; PASSED=$((PASSED + 1)); } \
        || { echo "FAIL  $bad broken PNG files"; FAILED=$((FAILED + 1)); FAILED_NAMES+=("png"); }
fi

# every sharpening option, at sizes down to 1x1
run "sharpening-resize" "effects=cas:dls:cas;casSharpness=3.0;casDenoise=0.6;casAntiHalo=0.4;casLumaOnly=on;dlsDenoise=0.9" resize

# the newer effects and the GPU times: sizes down to 1x1, every format, several swapchains and threads
run "new-effects-resize" "effects=rcas:grain:vignette;rcasDenoise=on;grainColored=on;showTimings=on" resize
run "new-effects-formats" "effects=rcas:grain:vignette:color:lut:deband:fxaa:smaa;lutFile=$LUT;showTimings=on" formats
run "timings-threads" "effects=cas:grain;showTimings=on" threads

# bypass: the layer stays out of the way completely
VKPOST_APP_NAME=stress-bypassed run "bypass-list" "effects=smaa:cas;bypassApps=other:Stress-Bypassed;depthCapture=on" resize
run "bypass" "effects=smaa:cas;bypass=on" multi

echo
echo "$PASSED passed, $FAILED failed"
[ "$FAILED" -eq 0 ] || { echo "failed: ${FAILED_NAMES[*]}"; exit 1; }
