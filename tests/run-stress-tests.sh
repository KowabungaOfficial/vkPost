#!/usr/bin/env bash
# Headless stress tests (tests/stress_test.cpp) under the Khronos validation layer with synchronization validation.
# Needs a Vulkan driver with VK_EXT_headless_surface (e.g. Mesa's lavapipe) and the validation layer.
#
# usage: tests/run-stress-tests.sh [build-dir]
#   SANITIZER_PRELOAD=/path/libasan.so:/path/libubsan.so  for a build with -Db_sanitize=address,undefined
#   STRESS_ONLY=<regular expression>  runs only the cases whose names match

set -u
# a crash in vkPost ends the program here, instead of being caught (tests/run-crash-tests.sh tests that)
export VKPOST_CRASH_GUARD=0

SRC_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="$(cd "${1:-$SRC_DIR/build}" && pwd)"
LIB="$BUILD_DIR/src/libvkpost.so"
TEST="$BUILD_DIR/tests/vkpost-stress-test"

for f in "$LIB" "$TEST"; do
    [ -f "$f" ] || { echo "$f not found, build with -Dtests=true first" >&2; exit 2; }
done

WORK="$(mktemp -d /tmp/vkpost-stress-XXXXXX)"
trap '[ -n "${KEEP_WORK:-}" ] || rm -rf "$WORK"' EXIT

export XDG_DATA_HOME="$WORK/data"
export XDG_CONFIG_HOME="$WORK/config"
export XDG_CACHE_HOME="$WORK/cache"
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
# STRESS_ONLY: whether a case is to run
selected() {
    [ -z "${STRESS_ONLY:-}" ] || [[ "$1" =~ $STRESS_ONLY ]]
}

# the problems in the log of a case that exited with code $2, empty if none
log_problems() {
    local log="$1" code="$2" problems=""
    [ "$code" -eq 0 ] || problems+="exit code $code; "
    if grep -qE 'VUID-|SYNC-HAZARD|UNASSIGNED-' "$log"; then
        problems+="validation errors: $(grep -oE '(VUID-[A-Za-z0-9_-]+|SYNC-HAZARD[A-Z_-]*|UNASSIGNED-[A-Za-z0-9_-]+)' "$log" | sort -u | tr '\n' ' '); "
    fi
    grep -qE 'ERROR: (AddressSanitizer|LeakSanitizer)|runtime error:' "$log" && problems+="sanitizer report; "
    # STRESS_EXPECTED_ERRORS: a pattern of errors the case expects
    local errors
    errors="$(grep 'vkPost err' "$log" | grep -vE "${STRESS_EXPECTED_ERRORS:-^$}")"
    [ -n "$errors" ] && problems+="$(head -n1 <<<"$errors"); "
    grep -q 'FAILED' "$log" && problems+="$(grep -m1 'FAILED' "$log"); "
    printf '%s' "$problems"
}

# reports a case: passed if there are no problems
report() {
    local name="$1" log="$2" problems="$3"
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

run() {
    local name="$1" config="$2"
    shift 2
    selected "$name" || return 0
    local log="$WORK/$name.log"
    printf 'effects = cas\nlutFile = %s\n' "$LUT" >"$VKPOST_CONFIG_FILE"
    VKPOST_CONFIG="$config;lutFile=$LUT" LD_PRELOAD="${SANITIZER_PRELOAD:-}" timeout 300 "$TEST" "$@" >"$log" 2>&1
    report "$name" "$log" "$(log_problems "$log" $?)"
}

# run_depth <name> <variant> <expected> <config file> [config file written on frame 10]
# tests/depth_test.cpp with an effect that shows the depth buffer: the middle of a screenshot near the end must be
# <expected> (64: the scene's depth of 0.25, 0: no depth buffer)
DEPTH_TEST="$BUILD_DIR/tests/vkpost-depth-test"
run_depth() {
    local name="$1" variant="$2" expected="$3" file="$4" later="${5:-}"
    selected "$name" || return 0
    local log="$WORK/$name.log" shots="$WORK/$name-shots" frames=60
    [ -n "$later" ] && frames=100
    mkdir -p "$shots"
    printf '%s\n' "$file" >"$VKPOST_CONFIG_FILE"
    VKPOST_LOG_LEVEL=info VKPOST_CONFIG="effects=depth;depth=$SRC_DIR/tests/shaders/Depth.fx;screenshotAtFrame=$((frames - 5));screenshotDir=$shots" \
        LD_PRELOAD="${SANITIZER_PRELOAD:-}" timeout 300 "$DEPTH_TEST" "$variant" "$frames" "$later" >"$log" 2>&1
    local code=$?
    if [ "$code" -eq 77 ]; then
        echo "SKIP  $name (the driver has no Vulkan 1.3)"
        return 0
    fi
    local problems value
    problems="$(log_problems "$log" "$code")"
    value="$(python3 - "$shots" <<'EOF'
import os, sys
from PIL import Image
files = sorted(os.listdir(sys.argv[1]))
if files:
    image = Image.open(os.path.join(sys.argv[1], files[-1])).convert("RGB")
    print(image.getpixel((image.width // 2, image.height // 2))[0])
else:
    print("none")
EOF
)"
    if [ "$value" = none ]; then
        problems+="no screenshot; "
    elif [ "$((value - expected))" -lt -2 ] || [ "$((value - expected))" -gt 2 ]; then
        problems+="the screenshot shows $value, not $expected ($(grep -m1 'depth buffer:' "$log")); "
    fi
    report "$name" "$log" "$problems"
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
STRESS_EXPECTED_ERRORS="autohdr: the window can't show HDR|some effects could not be loaded|failed: autohdr|config reloaded: " \
    VKPOST_STRESS_CHAINS="taa|cmaa2:taa|autohdr:cas|none|colorblind:nis:deband|taa:autohdr|cmaa2" \
    VKPOST_STRESS_OPTIONS="$(printf 'fpsLimit = 1000\ncmaa2Quality = ultra\ntaaBlend = 0.95')" run "reload-new-effects" "" reload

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
if [ -n "${STRESS_ONLY:-}" ]; then
    : # the screenshot checks need the overlay cases
elif [ "$shots" -ge 10 ] && ! find "$WORK/shots" -name '*.tmp' | grep -q .; then
    echo "PASS  screenshots ($shots PNG files)"
    PASSED=$((PASSED + 1))
else
    echo "FAIL  screenshots: only $shots PNG files"
    FAILED=$((FAILED + 1))
    FAILED_NAMES+=("screenshots")
fi
if [ -z "${STRESS_ONLY:-}" ] && command -v identify >/dev/null; then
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

# TAA, CMAA2, NIS, colorblind and the newer deband (TAA and CMAA2 have textures of a half, quarter, eighth and sixteenth of
# the size, and lists sized by the image): sizes down to 1x1, every format, several swapchains, threads and devices
AA="effects=taa:cmaa2:nis:colorblind:deband;cmaa2Quality=ultra;cmaa2ExtraSharpness=on;colorblindMode=simulate;debandIterations=4;showTimings=on"
run "aa-resize" "$AA" resize
run "aa-formats" "$AA" formats
run "aa-multi" "$AA" multi
run "aa-threads" "$AA" threads
run "aa-images" "$AA" images
run "aa-devices" "$AA" devices
run "aa-frames-odd" "effects=taa:cmaa2;taaMotionEstimation=off;cmaa2Quality=low" frames 60 33x17
run "aa-frames-tall" "effects=cmaa2:taa" frames 20 3x700
VKPOST_DISABLE_MUTABLE_FORMAT=1 run "aa-no-mutable" "effects=cmaa2:taa" resize
run "hud-frames" "effects=cas:grain:hud:colorblind;hudShow=on" frames 60
run "hud-tiny" "effects=cas:hud;hudAreas=0,0,50,50:90,90,20,20" frames 20 3x5
run "hud-resize" "effects=cas:taa:hud;$OVERLAY;splitViewOnLaunch=on" resize
run "hud-formats" "effects=cas:hud;frameGeneration=on" formats
VKPOST_DISABLE_MUTABLE_FORMAT=1 run "hud-no-mutable" "effects=hud:cas:hud" resize
run "aa-overlay" "effects=taa:cmaa2;$OVERLAY;screenshotAtFrame=2:9:33" resize

# the frame limiter from several threads and swapchains, with a limit high enough to keep the tests quick
run "fps-limit-threads" "effects=cas;fpsLimit=400" threads
run "fps-limit-multi" "effects=cas;fpsLimit=400;fpsLimitMethod=early" multi
STRESS_EXPECTED_ERRORS="settings that do nothing|fpsLimitMethod = nonsense: it is late or early" run "fps-limit-odd" "effects=cas;fpsLimit=-5;fpsLimitMethod=nonsense" frames 20

# low latency mode: several swapchains, threads, resizes, with and without effects
run "low-latency-multi" "effects=cas;maxFrameLatency=1" multi
run "low-latency-threads" "effects=none;maxFrameLatency=2" threads
run "low-latency-resize" "effects=taa:hdrtonemap;maxFrameLatency=3" resize
run "hdrtonemap-formats" "effects=hdrtonemap:cas;hdrSaturation=1.2;hdrBlackLevel=0.1" formats

# Auto HDR: on surfaces without HDR (headless) it's off with a message, never in a loop of new swapchains
NO_HDR="autohdr: the window can't show HDR|some effects could not be loaded|failed: autohdr"
STRESS_EXPECTED_ERRORS="$NO_HDR" run "autohdr-no-hdr" "effects=cas:autohdr;autoHdrFormat=scrgb" resize
STRESS_EXPECTED_ERRORS="$NO_HDR" run "autohdr-no-hdr-multi" "effects=autohdr" multi

# ReShade compute shaders, 1D and 3D textures, setup techniques, passes that keep pixels, depth: sizes down to 1x1, every
# swapchain format, several swapchains and threads
SHADERS="$SRC_DIR/tests/shaders"
COMPUTE="effects=store:volume:shared:mips:once:keep:oned:depth:smaa;store=Store@$SHADERS/Compute.fx;volume=Volume@$SHADERS/Compute.fx"
COMPUTE+=";shared=Shared@$SHADERS/Compute.fx;mips=Mips@$SHADERS/Compute.fx;once=$SHADERS/Once.fx;keep=Discard@$SHADERS/Keep.fx"
COMPUTE+=";oned=$SHADERS/Texture1D.fx;depth=$SHADERS/Depth.fx;smaaEdgeDetection=depth;depthCapture=on;showTimings=on"
run "compute-resize" "$COMPUTE" resize
run "compute-formats" "$COMPUTE" formats
run "compute-multi" "$COMPUTE" multi
run "compute-threads" "$COMPUTE" threads
run "compute-frames" "$COMPUTE" frames 60 33x17

# commands from outside while three threads present and resize (down to 1x1): every command, nonsense, odd files, from
# three senders at once; the game must take them without validation or sanitizer errors and remove its folder at the end
CONTROL="$XDG_CACHE_HOME/vkPost/control"
LONG_NAME="$(printf 'x%.0s' $(seq 1 3000))"
# each sender stops after this many commands, so that the game can finish its frames also where reloads are slow (in
# the sanitizer builds a reload takes half a second, and the game would only reload as long as commands come)
FLOOD_COMMANDS="${FLOOD_COMMANDS:-150}"
send_commands() {
    local seed="$1" i=0 folder command
    # (and the settings: the menu, set with values that fit, don't fit or aren't numbers, effects changed by set, unset,
    # reset, save into the config file while it's reloaded)
    local commands=("toggle" "on" "off" "split" "split on" "split off" "timings" "timings on" "screenshot" "reload"
        "preset next" "preset previous" "preset default" "preset a" "preset b" "preset nope" "preset $LONG_NAME" "dance"
        "TOGGLE" "  preset   a  " "split maybe"
        "menu" "menu on" "set casSharpness=0.9" "set casSharpness=nonsense colorSaturation=0.2" "set casSharpness=1e309"
        "set casSharpness=nan" "set colorGamma=-inf casDenoise=1" "set effects=smaa:cas" "set effects=nope:cas"
        "set $LONG_NAME=1" "set =" "unset casSharpness" "reset" "save" "set smaaEdgeDetection=depth" "menu off"
        "set fpsLimit=900" "set fpsLimit=-3" "set fpsLimit=1e12" "set fpsLimitMethod=early" "set fpsLimit=0"
        "set effects=taa:cmaa2" "set effects=autohdr:cas" "set colorblindType=nonsense" "set autoHdrPeakBrightness=nan"
        "set taaBlend=2" "set cmaa2Quality=extreme" "set debandIterations=99" "set maxFrameLatency=1" "set maxFrameLatency=9"
        "set maxFrameLatency=0" "set hdrPeakBrightness=400" "set effects=hdrtonemap:cas")
    while [ -e "$WORK/flooding" ] && [ "$i" -lt "$FLOOD_COMMANDS" ]; do
        for folder in "$CONTROL"/*/commands; do
            [ -d "$folder" ] || continue
            command="${commands[$(( (i * 5 + seed) % ${#commands[@]} ))]}" # 5 and 54 (the commands) are coprime: every command
            printf '%s\n' "$command" >"$folder/.flood-$seed" 2>/dev/null &&
                mv -f "$folder/.flood-$seed" "$folder/$(date +%s%N)-$seed-$i" 2>/dev/null
            i=$((i + 1))
        done
        sleep 0.01
    done
}
odd_files() {
    local folder n=0
    while [ -e "$WORK/flooding" ] && [ "$n" -lt 30 ]; do
        for folder in "$CONTROL"/*/commands; do
            [ -d "$folder" ] || continue
            n=$((n + 1))
            { head -c 10000 /dev/urandom >"$folder/.big" && mv -f "$folder/.big" "$folder/1-big-$n"; } 2>/dev/null   # too big: skipped
            { head -c 200 /dev/urandom >"$folder/.bin" && mv -f "$folder/.bin" "$folder/2-binary-$n"; } 2>/dev/null # garbage
            : 2>/dev/null >"$folder/3-empty-$n"
            mkdir "$folder/4-directory-$n" 2>/dev/null # not -p: that would make the folder again once the game removed it
            mkfifo "$folder/5-fifo-$n" 2>/dev/null                                                   # must not block
            ln -sf /dev/zero "$folder/6-zero-$n" 2>/dev/null                                         # nor this
            ln -sf /etc/passwd "$folder/7-link-$n" 2>/dev/null
        done
        sleep 0.2
    done
}
flood() {
    local name="$1"
    shift
    selected "$name" || return 0
    local log="$WORK/$name.log" problems=""
    printf 'effects = cas:color\nscreenshotDir = %s\n[a]\neffects = smaa:grain\n[b]\neffects = none\n' "$WORK/flood-shots" >"$WORK/flood.conf"
    touch "$WORK/flooding"
    VKPOST_CONFIG_FILE="$WORK/flood.conf" VKPOST_CONFIG="" VKPOST_LOG_LEVEL=info LD_PRELOAD="${SANITIZER_PRELOAD:-}" \
        timeout 300 "$TEST" "$@" >"$log" 2>&1 &
    local pid=$!
    send_commands 1 & local s1=$!
    send_commands 2 & local s2=$!
    send_commands 5 & local s3=$!
    odd_files & local s4=$!
    wait "$pid"
    local code=$?
    rm -f "$WORK/flooding"
    wait "$s1" "$s2" "$s3" "$s4" 2>/dev/null
    [ "$code" -eq 0 ] || problems+="exit code $code; "
    if grep -qE 'VUID-|SYNC-HAZARD|UNASSIGNED-' "$log"; then
        problems+="validation errors: $(grep -oE '(VUID-[A-Za-z0-9_-]+|SYNC-HAZARD[A-Z_-]*|UNASSIGNED-[A-Za-z0-9_-]+)' "$log" | sort -u | tr '\n' ' '); "
    fi
    grep -qE 'ERROR: (AddressSanitizer|LeakSanitizer)|runtime error:' "$log" && problems+="sanitizer report; "
    grep -q 'FAILED' "$log" && problems+="$(grep -m1 'FAILED' "$log"); "
    local taken
    taken="$(grep -c 'vkPost info:  command: ' "$log")"
    [ "$taken" -ge 20 ] || problems+="only $taken commands taken; "
    grep -qE 'vkPost info:  command: preset +a$' "$log" || problems+="no preset command; "
    # links aren't followed, garbage isn't logged as it is
    grep -q 'command: root:' "$log" && problems+="a symbolic link was followed; "
    LC_ALL=C grep -q '[^[:print:][:space:]]' "$log" && problems+="unprintable bytes in the log; "
    # whatever is left in the folder is the odd files; the folder itself must be gone
    [ -z "$(ls -A "$CONTROL" 2>/dev/null)" ] || problems+="control folders left: $(ls "$CONTROL"); "
    if [ -z "$problems" ]; then
        echo "PASS  $name ($taken commands)"
        PASSED=$((PASSED + 1))
    else
        echo "FAIL  $name: $problems"
        grep -E 'ERROR|runtime error|VUID|SYNC-HAZARD|FAILED' "$log" | head -20 | sed 's/^/      /'
        FAILED=$((FAILED + 1))
        FAILED_NAMES+=("$name")
    fi
}
flood "control-flood-threads" threads 600
flood "control-flood-frames" frames 1500 64x48

# RetroArch shader presets (librashader): frames, resizes, several devices and threads, rebuilt on config changes;
# LIBRASHADER_REQUIRED=1 fails without librashader instead of skipping
librashader_installed() {
    local dir
    for dir in ${LD_LIBRARY_PATH:+${LD_LIBRARY_PATH//:/ }}; do
        ls "$dir"/librashader.so* >/dev/null 2>&1 && return 0
    done
    ldconfig -p 2>/dev/null | grep -q 'librashader\.so'
}
RETROARCH="$SRC_DIR/tests/shaders/retroarch"
if librashader_installed; then
    RA="crt=$RETROARCH/two-passes.slangp;tex=$RETROARCH/fill.slangp;tex.FILL_FROM_LUT=1"
    run "retroarch-frames" "effects=crt:cas;$RA" frames 60
    run "retroarch-resize" "effects=tex:crt;$RA" resize
    run "retroarch-multi" "effects=crt;$RA" multi
    run "retroarch-threads" "effects=crt:cas;$RA" threads 40
    run "retroarch-images" "effects=tex;$RA" images
    VKPOST_DISABLE_MUTABLE_FORMAT=1 run "retroarch-no-mutable" "effects=crt;$RA" resize
    VKPOST_STRESS_CHAINS="crt|crt:cas|none|tex|cas:tex:crt" VKPOST_STRESS_OPTIONS="$(printf 'crt = %s\ntex = %s\ntex.FILL_FROM_LUT = 1' \
        "$RETROARCH/two-passes.slangp" "$RETROARCH/fill.slangp")" run "retroarch-reload" "" reload
elif [ -n "${LIBRASHADER_REQUIRED:-}" ]; then
    echo "FAIL  retroarch: librashader not found"
    FAILED=$((FAILED + 1))
    FAILED_NAMES+=("retroarch")
else
    echo "SKIP  RetroArch shaders (librashader isn't installed)"
fi

# upscaling: tests/hdr_test_layer.c gives the surface a fixed size like an X11 window's (a headless one has none), the
# program takes the smaller size vkPost tells it and vkPost upscales to the window's
TEST_LAYER="$BUILD_DIR/tests/libvkpost-test-hdr-layer.so"
if [ -f "$TEST_LAYER" ] && python3 -c 'import PIL' 2>/dev/null; then
    mkdir -p "$WORK/test-layer"
    printf '{"file_format_version": "1.1.2", "layer": {"name": "VK_LAYER_VKPOST_test_fake_hdr", "type": "GLOBAL", "library_path": "%s", "api_version": "1.3.0", "implementation_version": "1", "description": "fake HDR10 surfaces and window sizes", "functions": {"vkGetInstanceProcAddr": "vkPostTestHdr_GetInstanceProcAddr", "vkGetDeviceProcAddr": "vkPostTestHdr_GetDeviceProcAddr"}}}\n' \
        "$TEST_LAYER" >"$WORK/test-layer/layer.json"
    # run_upscale <name> <config> <expected screenshot: WIDTHxHEIGHT[:black-corner]> <scenario...>
    run_upscale() {
        local name="$1" config="$2" expected="$3"
        shift 3
        selected "$name" || return 0
        local shots="$WORK/$name-shots"
        mkdir -p "$shots"
        VK_ADD_LAYER_PATH="$WORK/test-layer" VK_INSTANCE_LAYERS="$VK_INSTANCE_LAYERS:VK_LAYER_VKPOST_test_fake_hdr" \
            VKPOST_TEST_WINDOW_SIZE=640x480 VKPOST_LOG_LEVEL=info run "$name" "$config;screenshotDir=$shots" "$@"
        [ -n "$expected" ] || return 0
        local found
        found="$(python3 - "$shots" <<'EOF'
import os, sys
from PIL import Image
files = sorted(f for f in os.listdir(sys.argv[1]) if not f.endswith("_original.png"))
if files:
    image = Image.open(os.path.join(sys.argv[1], files[-1])).convert("RGB")
    corner = image.getpixel((1, 1))
    print("%dx%d%s" % (image.width, image.height, ":black-corner" if max(corner) < 4 else ""))
else:
    print("no screenshot")
EOF
)"
        if [ "$found" = "$expected" ]; then
            echo "PASS  $name-screenshot"
            PASSED=$((PASSED + 1))
        else
            echo "FAIL  $name-screenshot: $found, expected $expected"
            FAILED=$((FAILED + 1))
            FAILED_NAMES+=("$name-screenshot")
        fi
    }
    run_upscale "upscale-fsr" "effects=cas;upscale=fsr;renderScale=0.5;screenshotAtFrame=50" 640x480 frames 60
    run_upscale "upscale-nis" "effects=cas;upscale=nis;renderScale=0.6;upscaleSharpness=0.7;screenshotAtFrame=50" 640x480 frames 60
    run_upscale "upscale-temporal" "effects=cas;upscale=temporal;renderScale=0.5;screenshotAtFrame=50" 640x480 frames 60
    run_upscale "upscale-temporal-resize" "effects=smaa;upscale=temporal;renderScale=0.67;upscaleSharpness=0" "" resize
    run_upscale "upscale-temporal-formats" "effects=color;upscale=temporal;renderScale=0.5" "" formats
    run_upscale "upscale-fsr-no-rcas" "effects=smaa;upscale=fsr;upscaleSharpness=0;renderScale=0.67;screenshotAtFrame=50" 640x480 frames 60
    run_upscale "upscale-integer" "effects=cas;upscale=integer;renderResolution=300x200;screenshotAtFrame=50" 640x480:black-corner frames 60
    run_upscale "upscale-sharp-overlay" "effects=none;upscale=sharp;renderScale=0.4;screenshotAtFrame=50;screenshotOriginal=on;splitViewOnLaunch=on;osdOnLaunch=on" \
        640x480 frames 60
    run_upscale "upscale-bilinear-multi" "effects=cas;upscale=bilinear" "" multi
    run_upscale "upscale-resize" "effects=smaa:cas;upscale=fsr;renderScale=0.7" "" resize
    run_upscale "upscale-threads" "effects=cas;upscale=fsr" "" threads
    run_upscale "upscale-formats" "effects=color;upscale=fsr;renderScale=0.5" "" formats
    # nothing to upscale (renderScale 1.0, a renderResolution larger than the window): the swapchain isn't made again and
    # again
    for config in "renderScale=1.0" "renderResolution=4000x3000"; do
        name="upscale-nothing-${config%%=*}"
        run_upscale "$name" "effects=cas;upscale=fsr;$config" "" frames 30
        if selected "$name"; then
            made=$(grep -c '^swapchain ' "$WORK/$name.log")
            if [ "$made" -eq 1 ]; then
                echo "PASS  $name-once"
                PASSED=$((PASSED + 1))
            else
                echo "FAIL  $name-once: the swapchain was made $made times"
                FAILED=$((FAILED + 1))
                FAILED_NAMES+=("$name-once")
            fi
        fi
    done
    # turned on and off while running: the program makes its swapchain again when vkPost asks (VK_SUBOPTIMAL_KHR)
    STRESS_EXPECTED_ERRORS='upscale: unknown upscaler|some effects could not be loaded|config reloaded: ' \
        VKPOST_STRESS_CHAINS=$'cas\nupscale = fsr\nrenderScale = 0.5|smaa\nupscale = off|none\nupscale = integer\nrenderScale = 0.5|cas\nupscale = sharp\nrenderScale = 0.6|cas\nupscale = nonsense' \
        run_upscale "upscale-reload" "" "" reload

    # supersampling: the program takes a larger size than the window's, vkPost scales its picture down before the effects
    run_upscale "supersampling" "effects=cas;supersampling=2;screenshotAtFrame=50" 640x480 frames 60
    run_upscale "supersampling-none" "effects=none;supersampling=1.5;screenshotAtFrame=50" 640x480 frames 60
    run_upscale "supersampling-resolution" "effects=smaa:cas;supersampling=1920x1200;supersamplingSharpness=1;screenshotAtFrame=50" 640x480 frames 60
    run_upscale "supersampling-overlay" "effects=color;supersampling=1.25;screenshotAtFrame=50;screenshotOriginal=on;splitViewOnLaunch=on;osdOnLaunch=on" 640x480 frames 60
    run_upscale "supersampling-not-upscale" "effects=cas;supersampling=2;upscale=fsr;renderScale=0.5;screenshotAtFrame=50" 640x480 frames 60
    run_upscale "supersampling-multi" "effects=cas;supersampling=2" "" multi
    run_upscale "supersampling-resize" "effects=smaa:cas;supersampling=1.5" "" resize
    run_upscale "supersampling-threads" "effects=cas;supersampling=1.75" "" threads
    run_upscale "supersampling-formats" "effects=color;supersampling=2" "" formats
    run_upscale "supersampling-hud-framegen" "effects=cas:hud;frameGeneration=on;supersampling=1.5" "" frames 40
    run_upscale "supersampling-crt" "effects=cas;crtBeam=on;crtBeamFrames=3;supersampling=1.5" "" frames 40
    # games that are HDR themselves (HDR10 and scRGB swapchains, tests/hdr_test_layer.c): every effect, the scaling, the
    # frames in between and the overlay, with their signals
    run_hdr_game() {
        local name="$1" config="$2"
        selected "$name" || return 0
        VK_ADD_LAYER_PATH="$WORK/test-layer" VK_INSTANCE_LAYERS="$VK_INSTANCE_LAYERS:VK_LAYER_VKPOST_test_fake_hdr" \
            VKPOST_TEST_HDR_FORMATS=1 VKPOST_TEST_WINDOW_SIZE=256x144 VKPOST_LOG_LEVEL=info run "$name" "$config" formats
    }
    run_hdr_game "hdr-game-sharpening" "effects=cas:dls:rcas:nis:fxaa;$OVERLAY;splitViewOnLaunch=on"
    run_hdr_game "hdr-game-aa" "effects=smaa:cmaa2:taa:deband;$OVERLAY;splitViewOnLaunch=on"
    run_hdr_game "hdr-game-color" "effects=color:lut:colorblind:grain:vignette;lutFile=$LUT;$OVERLAY"
    run_hdr_game "hdr-game-tonemap" "effects=hdrtonemap:hud;hdrPeakBrightness=600;$OVERLAY"
    run_hdr_game "hdr-game-upscale" "effects=cas;upscale=fsr;renderScale=0.5"
    run_hdr_game "hdr-game-temporal" "effects=cas;upscale=temporal;renderScale=0.5"
    run_hdr_game "hdr-game-supersampling" "effects=cas;supersampling=2"
    run_hdr_game "hdr-game-framegen" "effects=cas;frameGeneration=3"
    run_hdr_game "hdr-game-crt" "effects=cas;crtBeam=on"
    # their screenshots: a PNG of each, and a file with the HDR picture of the two that have one
    for format in png avif off; do
        name="hdr-game-screenshots-$format"
        selected "$name" || continue
        mkdir -p "$WORK/$name"
        run_hdr_game "$name" "effects=cas;screenshotAtFrame=2:6:10:14:18:22:26:30:34:38;screenshotDir=$WORK/$name;$([ "$format" = off ] && echo screenshotHdr=off || echo "screenshotHdrFormat=$format")"
        pngs="$(find "$WORK/$name" -name '*.png' ! -name '*_hdr.png' | wc -l)"
        hdr="$(find "$WORK/$name" -name '*_hdr.*' | wc -l)"
        other="$(find "$WORK/$name" -name '*_hdr.*' ! -name "*_hdr.$format" | wc -l)"
        # (without an encoder for AVIF they are PNGs)
        [ "$format" = avif ] && other=0
        if [ "$pngs" -ge 3 ] && [ "$hdr" = "$([ "$format" = off ] && echo 0 || echo 2)" ] && [ "$other" = 0 ]; then
            echo "PASS  $name-files"
            PASSED=$((PASSED + 1))
        else
            echo "FAIL  $name-files: $pngs PNGs, $hdr HDR files: $(ls "$WORK/$name" | tr '\n' ' ')"
            FAILED=$((FAILED + 1))
            FAILED_NAMES+=("$name-files")
        fi
    done
    if selected "supersampling"; then
        if grep -q 'supersampling: the game renders at 1280x960, scaled down to 640x480' "$WORK/supersampling.log"; then
            echo "PASS  supersampling-size"
            PASSED=$((PASSED + 1))
        else
            echo "FAIL  supersampling-size: $(grep -m1 supersampling: "$WORK/supersampling.log")"
            FAILED=$((FAILED + 1))
            FAILED_NAMES+=("supersampling-size")
        fi
    fi
    STRESS_EXPECTED_ERRORS="supersampling: .*isn't 1 to 4|some effects could not be loaded|config reloaded: " \
        VKPOST_STRESS_CHAINS=$'cas\nsupersampling = 2|smaa\nsupersampling = off|cas\nsupersampling = 1.5\nupscale = nis|none\nupscale = fsr\nrenderScale = 0.5|cas\nsupersampling = 2\nsupersamplingSharpness = 0|cas\nsupersampling = 2\nsupersamplingSharpness = 1|cas\nsupersampling = nonsense' \
        run_upscale "supersampling-reload" "" "" reload
    # programs that only make a new swapchain when they get no image of the old one
    for function in 1 2; do
        VKPOST_STRESS_CHAINS=$'cas\nsupersampling = 2' run_upscale "supersampling-acquire-$function" "" "" acquire "$function"
        VKPOST_STRESS_CHAINS=$'none\nupscale = fsr\nrenderScale = 0.5' run_upscale "upscale-acquire-$function" "" "" acquire "$function"
    done
else
    echo "SKIP  upscaling (the test layer or python3-pil missing)"
fi

# frames vkPost presents between the game's: black frames, CRT subframes and generated frames, each in a swapchain image
# vkPost acquires itself, under the validation layers (synchronization of its own submissions and presents)
for mode in "bfi=on" "bfi=on;bfiFrames=3" "crtBeam=on" "crtBeam=on;crtBeamFrames=8" "frameGeneration=on" "frameGeneration=3" "frameGeneration=4" \
    "frameGeneration=adaptive" "frameGeneration=adaptive;frameGenerationMax=3;refreshRate=144"; do
    tag="$(tr -c 'a-zA-Z0-9' '-' <<<"$mode" | sed 's/-*$//')"
    run "extra-$tag-frames" "effects=cas;$mode" frames 60
    run "extra-$tag-none" "effects=none;$mode" frames 30
    run "extra-$tag-resize" "effects=smaa;$mode" resize
    run "extra-$tag-multi" "effects=cas;$mode" multi
    run "extra-$tag-threads" "effects=cas;$mode" threads 40
    run "extra-$tag-overlay" "effects=color;$mode;$OVERLAY;screenshotAtFrame=5:20" frames 30
done
# with upscaling and the HDR formats (the subframes and generated frames in the window's size and format)
if [ -f "$TEST_LAYER" ] && python3 -c 'import PIL' 2>/dev/null; then
    run_upscale "extra-crt-upscale" "effects=cas;crtBeam=on;crtBeamFrames=3;upscale=fsr;renderScale=0.5" "" frames 40
    run_upscale "extra-framegen-upscale" "effects=cas;frameGeneration=on;upscale=sharp;renderScale=0.5" "" frames 40
    run_upscale "extra-framegen4-temporal" "effects=cas;frameGeneration=4;upscale=temporal;renderScale=0.5" "" frames 40
    run_upscale "extra-hud-framegen-temporal" "effects=cas:hud;frameGeneration=on;upscale=temporal;renderScale=0.5" "" frames 40
    run_upscale "extra-hud-framegen-fsr" "effects=cas:hud:color;frameGeneration=3;upscale=fsr;renderScale=0.5" "" frames 40
fi
run "extra-framegen4-formats" "effects=color;frameGeneration=4" formats
run "extra-crt-formats" "effects=color;crtBeam=on" formats
run "extra-framegen-formats" "effects=color;frameGeneration=on" formats
# switched while running: the program makes its swapchain again when vkPost asks (a new image count and present mode)
STRESS_EXPECTED_ERRORS='only one of frameGeneration|config reloaded: |some effects could not be loaded|crtBeamFrames: ' \
    VKPOST_STRESS_CHAINS=$'cas\nbfi = on|cas\ncrtBeam = on\ncrtBeamFrames = 4|none\nframeGeneration = on|smaa\nbfi = on\ncrtBeam = on|cas|cas\ncrtBeam = on\ncrtBeamFrames = 12' \
    run "extra-reload" "" reload
# adaptive frame generation switching between none and 4x while presenting (the screen's refresh rate set to 24 and
# 1000 Hz in turn): its passes are built again each time, the swapchain stays
STRESS_EXPECTED_ERRORS='config reloaded: ' \
    VKPOST_STRESS_CHAINS=$'cas\nframeGeneration = adaptive\nrefreshRate = 1000|cas\nframeGeneration = adaptive\nrefreshRate = 24' \
    run "extra-adaptive-reload" "" reload

# upscaling in windows whose size the program chooses (headless surfaces, like native Wayland ones): each new size is learned
# and upscaled to; a program that keeps to its own size is asked three times and then left alone
VKPOST_LOG_LEVEL=info run "upscale-own-window" "effects=cas;upscale=fsr;renderScale=0.5" frames 60
VKPOST_LOG_LEVEL=info run "upscale-own-window-resize" "effects=smaa;upscale=nis;renderScale=0.67" resize
run "upscale-own-window-multi" "effects=color;upscale=bilinear" multi
run "upscale-own-window-threads" "effects=cas;upscale=temporal;renderScale=0.5" threads
run "supersampling-own-window" "effects=cas;supersampling=2" frames 60
run "supersampling-own-window-resize" "effects=smaa;supersampling=1.5" resize
run "supersampling-own-window-multi" "effects=color;supersampling=1.25" multi
# (the validation layer is right that the size isn't the one the surface has)
VK_INSTANCE_LAYERS="" VKPOST_STRESS_OWN_SIZE=1 VKPOST_LOG_LEVEL=info \
    STRESS_EXPECTED_ERRORS="the game renders at the size of its window whatever it is told" \
    run "upscale-refused" "effects=cas;upscale=fsr;renderScale=0.5" frames 1000
if selected upscale-own-window-resize && ! grep -q 'upscale: the game renders at 685x515, upscaled to 1023x769' "$WORK/upscale-own-window-resize.log"; then
    echo "FAIL  upscale-own-window-sizes: $(grep 'upscale: the game renders' "$WORK/upscale-own-window-resize.log" | sort -u | head -n 4 | tr '\n' ';')"
    FAILED=$((FAILED + 1))
    FAILED_NAMES+=("upscale-own-window-sizes")
fi
if selected upscale-refused; then
    asked="$(grep -c 'upscale: a new swapchain for the new size' "$WORK/upscale-refused.log")"
    if [ "$asked" -ge 2 ] && [ "$asked" -le 3 ] && grep -q 'renders at the size of its window whatever it is told' "$WORK/upscale-refused.log"; then
        echo "PASS  upscale-refused-asks ($asked times)"
        PASSED=$((PASSED + 1))
    else
        echo "FAIL  upscale-refused-asks: asked $asked times"
        FAILED=$((FAILED + 1))
        FAILED_NAMES+=("upscale-refused-asks")
    fi
fi

# depth capture: the scene's depth buffer of several, in the layouts games leave it in, turned on and off while running
if [ -f "$DEPTH_TEST" ] && python3 -c 'import PIL' 2>/dev/null; then
    for variant in renderpass readonly dynamic stencil imageless secondary order resize memreq; do
        run_depth "depth-$variant" "$variant" 64 "depthCapture = on"
    done
    # a game that clears the scene's depth before it draws the weapon: the scene's with depthBeforeClear (the default), the
    # weapon's without it, or where the depth can't be copied
    for variant in renderpass stencil dynamic attachments image secondary two resize corner never; do
        run_depth "depth-cleared-$variant" "cleared-$variant" 64 "depthCapture = on"
    done
    run_depth "depth-cleared-query" cleared-query 255 "depthCapture = on"
    run_depth "depth-cleared-off" cleared-renderpass 255 "$(printf 'depthCapture = on\ndepthBeforeClear = off')"
    run_depth "depth-cleared-turned-off" cleared-dynamic 0 "depthCapture = on" "depthCapture = off"
    run_depth "depth-turned-on" renderpass 64 "depthCapture = off" "depthCapture = on"
    run_depth "depth-turned-on-dynamic" dynamic 64 "depthCapture = off" "depthCapture = on"
    run_depth "depth-turned-off" readonly 0 "depthCapture = on" "depthCapture = off"
    # without depthCaptureLive it can't be turned on later, the game runs untouched
    run_depth "depth-not-live" renderpass 0 "$(printf 'depthCapture = off\ndepthCaptureLive = off')" "$(printf 'depthCapture = on\ndepthCaptureLive = off')"
    run_depth "depth-off" dynamic 0 "depthCapture = off"
    run_depth "depth-on-not-live" stencil 64 "$(printf 'depthCapture = on\ndepthCaptureLive = off')"
else
    echo "SKIP  depth capture (vkpost-depth-test or python3-pil missing)"
fi

# bypass: the layer stays out of the way completely
VKPOST_APP_NAME=stress-bypassed run "bypass-list" "effects=smaa:cas;bypassApps=other:Stress-Bypassed;depthCapture=on" resize
run "bypass" "effects=smaa:cas;bypass=on" multi

echo
echo "$PASSED passed, $FAILED failed"
[ "$FAILED" -eq 0 ] || { echo "failed: ${FAILED_NAMES[*]}"; exit 1; }
