#!/usr/bin/env bash
# Makes the website's before/after pictures (site/images) with vkPost itself: tools/scenes.py draws the scenes, the stress
# test program shows each one (tests/stress_test.cpp's image scenario) with vkPost as a layer, and vkPost's screenshots
# with screenshotOriginal = on are the picture without the effect and with it.
#
# usage: site/tools/make-images.sh [build-dir [name...]]    (a build with -Dtests=true; a Vulkan driver, lavapipe is
#   enough); with names (sharpen, crt, ...) only those pictures are made again
#   RESHADE_SHADERS=/path/to/crt-royale[:/path/to/reshade-shaders]   for the CRT picture (skipped without crt-royale.fx)
set -euo pipefail

SITE="$(cd "$(dirname "$0")/.." && pwd)"
SRC_DIR="$(cd "$SITE/.." && pwd)"
BUILD_DIR="$(cd "${1:-$SRC_DIR/build}" && pwd)"
TEST="$BUILD_DIR/tests/vkpost-stress-test"
TEST_LAYER="$BUILD_DIR/tests/libvkpost-test-hdr-layer.so"
OUT="$SITE/images"
ONLY=" ${*:2} "
[ -x "$TEST" ] || { echo "no $TEST: build with -Dtests=true" >&2; exit 1; }

WORK="$(mktemp -d /tmp/vkpost-site-XXXXXX)"
trap 'rm -rf "$WORK"' EXIT
export XDG_DATA_HOME="$WORK/data" XDG_CONFIG_HOME="$WORK/config" XDG_CACHE_HOME="$WORK/cache"
mkdir -p "$XDG_DATA_HOME/vulkan/implicit_layer.d" "$XDG_CONFIG_HOME" "$WORK/test-layer" "$OUT"
sed "s|\"library_path\": \"[^\"]*\"|\"library_path\": \"$BUILD_DIR/src/libvkpost.so\"|" "$BUILD_DIR/config/vkPost.json" \
    >"$XDG_DATA_HOME/vulkan/implicit_layer.d/vkPost.json"
# the test layer gives the headless surface a window's size, for upscaling
printf '{"file_format_version": "1.1.2", "layer": {"name": "VK_LAYER_VKPOST_test_fake_hdr", "type": "GLOBAL", "library_path": "%s", "api_version": "1.3.0", "implementation_version": "1", "description": "window sizes", "functions": {"vkGetInstanceProcAddr": "vkPostTestHdr_GetInstanceProcAddr", "vkGetDeviceProcAddr": "vkPostTestHdr_GetDeviceProcAddr"}}}\n' \
    "$TEST_LAYER" >"$WORK/test-layer/layer.json"
export ENABLE_VKPOST=1 VKPOST_LOG_LEVEL=warn VKPOST_CONFIG_FILE="$WORK/vkPost.conf"
printf 'effects = none\n' >"$VKPOST_CONFIG_FILE"

python3 "$SITE/tools/scenes.py" "$WORK/scenes" >/dev/null

# the options of a preset in presets/, for VKPOST_CONFIG
preset() {
    grep -v '^\s*#' "$SRC_DIR/presets/$1.conf" | grep '=' | sed 's/\s*=\s*/=/' | paste -sd';'
}

# shot <scene> <config> <output file> [original output file] [extra env...]: vkPost's screenshot of the scene with config,
# of frame SHOT_AT (8; effects with a history, like CRT-Royale's, need more)
shot() {
    local scene="$1" config="$2" out="$3" original="${4:-}"
    shift 4 || shift $#
    local dir
    dir="$WORK/shots-$(basename "$out")"
    rm -rf "$dir" && mkdir -p "$dir"
    local at="${SHOT_AT:-8}"
    env "$@" VKPOST_CONFIG="$config;screenshotAtFrame=$at;screenshotOriginal=on;screenshotDir=$dir;osdOnLaunch=off" \
        "$TEST" image "$WORK/scenes/$scene.ppm" $((at + 4)) >"$dir.log" 2>&1 || { cat "$dir.log" >&2; return 1; }
    local after="" before="" file
    for file in "$dir"/*.png; do
        case "$file" in
            *_original.png) before="$file" ;;
            *.png) [ -f "$file" ] && after="$file" ;;
        esac
    done
    [ -n "$after" ] && [ -n "$before" ] || { echo "no screenshot of $scene ($config):" >&2; cat "$dir.log" >&2; return 1; }
    cp "$after" "$out"
    [ -z "$original" ] || cp "$before" "$original"
}

# webp <png> <webp> [scale] [quality]: for the page (scale 2: pixels twice as large, to see the edges anti-aliasing
# smooths)
webp() {
    python3 - "$1" "$2" "${3:-1}" "${4:-88}" <<'EOF'
import sys
from PIL import Image
image = Image.open(sys.argv[1]).convert("RGB")
scale = int(sys.argv[3])
if scale > 1:
    image = image.resize((image.width * scale, image.height * scale), Image.NEAREST)
image.save(sys.argv[2], "WEBP", quality=int(sys.argv[4]), method=6)
EOF
}

# wanted <name>: is this picture to be made?
wanted() { [[ "$ONLY" == "  " || "$ONLY" == *" $1 "* ]]; }

# pair <name> <scene> <config> [scale] [quality]
pair() {
    local name="$1" scene="$2" config="$3" scale="${4:-1}" quality="${5:-88}"
    wanted "$name" || return 0
    shot "$scene" "$config" "$WORK/$name-after.png" "$WORK/$name-before.png"
    webp "$WORK/$name-before.png" "$OUT/$name-before.webp" "$scale" "$quality"
    webp "$WORK/$name-after.png" "$OUT/$name-after.webp" "$scale" "$quality"
    echo "$name"
}

# strong enough to see at a glance: vkPost.conf's recommendation for sharpness above 1
pair sharpen ruins "effects=cas;casSharpness=2.0;casAntiHalo=0.5" 2
pair antialiasing city "effects=smaa" 2
# the threshold above the size of the sky's bands (10 levels); a high quality, for WebP makes bands of its own
pair deband sky "effects=deband;debandThreshold=12;debandWeber=0.5;debandRange=48;debandIterations=4" 1 97
pair vivid landscape "$(preset vivid)"
pair cinematic landscape "$(preset cinematic)"
pair colorblind chart "$(preset colorblind-deuteranopia)"

# CRT-Royale, a ReShade shader: needs the shader and ReShade's headers
crt="" includes=""
IFS=':' read -ra roots <<<"${RESHADE_SHADERS:-}"
for root in "${roots[@]}"; do
    [ -n "$root" ] || continue
    found="$(find "$root" -name crt-royale.fx 2>/dev/null | head -n1)"
    [ -z "$found" ] || crt="$found"
    includes+="${includes:+:}$root/**"
done
if ! wanted crt; then
    :
elif [ -n "$crt" ]; then
    SHOT_AT=80 pair crt pixels "effects=crtroyale;crtroyale=$crt;reshadeIncludePath=$includes;reshadeTexturePath=$includes"
else
    echo "skipped crt (no crt-royale.fx in RESHADE_SHADERS)"
fi

# upscaling from half the window's size: bilinear (what a game's own stretch looks like) and FSR 1
if ! wanted upscale; then
    :
elif [ -f "$TEST_LAYER" ]; then
    upscaled() {
        shot ruins-sharp "effects=none;upscale=$1;renderScale=0.5" "$WORK/upscale-$1.png" "" \
            VK_ADD_LAYER_PATH="$WORK/test-layer" VK_INSTANCE_LAYERS=VK_LAYER_VKPOST_test_fake_hdr VKPOST_TEST_WINDOW_SIZE=960x540
    }
    upscaled bilinear
    upscaled fsr
    webp "$WORK/upscale-bilinear.png" "$OUT/upscale-before.webp"
    webp "$WORK/upscale-fsr.png" "$OUT/upscale-after.webp"
    echo "upscale"
else
    echo "skipped upscale (no $TEST_LAYER)"
fi
ls -la "$OUT"
