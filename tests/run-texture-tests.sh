#!/usr/bin/env bash
# anisotropicFiltering and textureLodBias, and the sharper textures that upscaling brings: which level of its textures' mipmaps
# a Vulkan game (tests/vulkan_texture_test.cpp) and an OpenGL game (tests/gl/gl_texture_test.c) get to see.
#
#   tests/run-texture-tests.sh <build folder>      (a build with -Dtests=true; an X display for the OpenGL part)
#
# SANITIZER_PRELOAD: the sanitizers' libraries for a build with them, as for tests/run-gl-tests.sh.
set -uo pipefail
export VKPOST_CRASH_GUARD=0

BUILD_DIR="$(realpath "${1:?usage: $0 <build folder>}")"
WORK="$(mktemp -d /tmp/vkpost-textures-XXXXXX)"
trap 'rm -rf "$WORK"' EXIT
mkdir -p "$WORK/data/vulkan/implicit_layer.d" "$WORK/layers"
sed "s|\"library_path\": \"[^\"]*\"|\"library_path\": \"$BUILD_DIR/src/libvkpost.so\"|" "$BUILD_DIR/config/vkPost.json" \
    >"$WORK/data/vulkan/implicit_layer.d/vkPost.json"
printf '{"file_format_version": "1.1.2", "layer": {"name": "VK_LAYER_VKPOST_test_fault", "type": "GLOBAL", "library_path": "%s", "api_version": "1.3.0", "implementation_version": "1", "description": "lets calls fail", "functions": {"vkGetInstanceProcAddr": "vkPostTestFault_GetInstanceProcAddr", "vkGetDeviceProcAddr": "vkPostTestFault_GetDeviceProcAddr"}}}\n' \
    "$BUILD_DIR/tests/libvkpost-test-fault-layer.so" >"$WORK/layers/fault.json"
unset ENABLE_VKPOST DISABLE_VKPOST VKPOST_CONFIG
export VKPOST_CONFIG_FILE=/dev/null XDG_CACHE_HOME="$WORK/cache" VKPOST_LOG_LEVEL=warn

PASSED=0
FAILED=0
# expect <name> <way> <levels>: what the program printed for this way (drivers round the levels in their own ways)
expect() {
    local found
    found="$(sed -n "s/^$2 //p" "$WORK/out")"
    if awk -v a="$found" -v b="$3" 'BEGIN { n = split(a, x, " "); if (n != split(b, y, " ")) exit 1; for (i = 1; i <= n; i++) { d = x[i] - y[i]; if (d < -0.11 || d > 0.11) exit 1 } exit 0 }'; then
        PASSED=$((PASSED + 1))
    else
        FAILED=$((FAILED + 1))
        echo "FAIL  $1: $2 is \"$found\" instead of \"$3\""
    fi
}
# nothing wrong <name>: no errors, and no changes of the game's own structures
fine() {
    if grep -qE 'vkPost err|VUID-|AddressSanitizer|runtime error|an OpenGL error|has changed' "$WORK/out"; then
        FAILED=$((FAILED + 1))
        echo "FAIL  $1: $(grep -m1 -E 'vkPost err|VUID-|AddressSanitizer|runtime error|an OpenGL error|has changed' "$WORK/out" | cut -c1-300)"
    else
        PASSED=$((PASSED + 1))
    fi
}

vulkan() { # <config> [argument]
    XDG_DATA_HOME="$WORK/data" ENABLE_VKPOST=1 VKPOST_CONFIG="$1" VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation \
        "$BUILD_DIR/tests/vkpost-vulkan-texture-test" ${2:-} >"$WORK/out" 2>&1
}
heap() { # <config>: a driver with VK_EXT_descriptor_heap
    XDG_DATA_HOME="$WORK/data" ENABLE_VKPOST=1 VKPOST_CONFIG="$1" VK_LAYER_PATH="$WORK/layers" VK_INSTANCE_LAYERS=VK_LAYER_VKPOST_test_fault \
        VKPOST_TEST_DESCRIPTOR_HEAP=1 "$BUILD_DIR/tests/vkpost-vulkan-texture-test" >"$WORK/out" 2>&1
}
for features in "" features2; do
    name="Vulkan${features:+ with VkPhysicalDeviceFeatures2}"
    vulkan "effects=cas" $features
    for way in "repeat 2.0 3.0" "clamp 2.0 3.0" "nearest 2.0 3.0" "plain 0.3 0.3" "bias 2.5 3.5"; do expect "$name, off" "${way%% *}" "${way#* }"; done
    fine "$name, off"
    vulkan "effects=cas;anisotropicFiltering=16" $features
    for way in "repeat 2.0 0.0" "clamp 2.0 0.0" "nearest 2.0 3.0" "plain 0.3 0.3" "bias 2.5 0.5"; do expect "$name, anisotropicFiltering = 16" "${way%% *}" "${way#* }"; done
    fine "$name, anisotropicFiltering = 16"
    vulkan "effects=cas;anisotropicFiltering=4x" $features
    expect "$name, anisotropicFiltering = 4x" repeat "2.0 1.0"
    vulkan "effects=cas;textureLodBias=-1" $features
    for way in "repeat 1.0 2.0" "clamp 2.0 3.0" "nearest 2.0 3.0" "plain 0.3 0.3" "bias 1.5 2.5"; do expect "$name, textureLodBias = -1" "${way%% *}" "${way#* }"; done
    fine "$name, textureLodBias = -1"
done
# upscaling brings its own, but not for pixel art
vulkan "effects=cas;upscale=fsr;renderScale=0.5"
expect "upscale = fsr" repeat "1.0 2.0"
vulkan "effects=cas;upscale=fsr;renderScale=0.5;textureLodBias=1"
expect "upscale = fsr, textureLodBias = 1" repeat "2.0 3.0"
vulkan "effects=cas;upscale=integer"
expect "upscale = integer" repeat "2.0 3.0"
vulkan "effects=cas;upscale=fsr;renderScale=0.5;supersampling=2"
expect "upscale = fsr with supersampling" repeat "2.0 3.0"
vulkan "effects=cas;textureLodBias=nan;anisotropicFiltering=lots"
expect "numbers that aren't any" repeat "2.0 3.0"
vulkan "effects=cas;textureLodBias=-1;bypass=on"
expect "bypass = on" repeat "2.0 3.0"
# DXVK 3 and VKD3D-Proton
heap "effects=cas"
expect "VK_EXT_descriptor_heap, off" heap "0.0 0.0"
heap "effects=cas;anisotropicFiltering=8;textureLodBias=-0.5"
expect "VK_EXT_descriptor_heap" heap "8.0 -0.5"
expect "VK_EXT_descriptor_heap, a shadow's" heap-shadow "0.0 0.0"
fine "VK_EXT_descriptor_heap"

GL_APP="$BUILD_DIR/tests/vkpost-gl-texture-test"
if [ -x "$GL_APP" ] && [ -n "${DISPLAY:-}" ]; then
    gl() { # <config> [the game's own bias and anisotropy]
        local config="$1"
        shift
        VKPOST_CONFIG="$config" LD_PRELOAD="${SANITIZER_PRELOAD:+$SANITIZER_PRELOAD:}$BUILD_DIR/src/libvkpost-gl.so" "$GL_APP" "$@" >"$WORK/out" 2>&1
    }
    WAYS="texture texturef textureiv texturefv sampler direct"
    gl "effects=cas"
    grep -q '^directext' "$WORK/out" && WAYS+=" directext"
    for way in $WAYS nearest; do expect "OpenGL, off" "$way" "2.0 3.0"; done
    gl "effects=cas;anisotropicFiltering=16"
    for way in $WAYS; do expect "OpenGL, anisotropicFiltering = 16" "$way" "2.0 0.0"; done
    expect "OpenGL, anisotropicFiltering = 16" nearest "2.0 3.0"
    expect "OpenGL, anisotropicFiltering = 16" plain "0.0 0.0"
    fine "OpenGL, anisotropicFiltering = 16"
    gl "effects=cas;textureLodBias=-1"
    for way in $WAYS; do expect "OpenGL, textureLodBias = -1" "$way" "1.0 2.0"; done
    expect "OpenGL, textureLodBias = -1" nearest "2.0 3.0"
    fine "OpenGL, textureLodBias = -1"
    gl "effects=cas;upscale=fsr;renderScale=0.5"
    for way in $WAYS; do expect "OpenGL, upscale = fsr" "$way" "1.0 2.0"; done
    # the game's own numbers are added to, and kept if they're higher
    gl "effects=cas;anisotropicFiltering=8;textureLodBias=-1" -0.5 2
    for way in texture texturef textureiv texturefv sampler; do expect "OpenGL, a game with its own numbers" "$way" "0.5 0.0"; done
    expect "OpenGL, a game with its own numbers" direct "1.0 0.0"
    gl "effects=cas;anisotropicFiltering=2" 0 16
    expect "OpenGL, a game with more filtering" texture "2.0 0.0"
    gl "effects=cas;textureLodBias=-1;bypass=on"
    expect "OpenGL, bypass = on" texture "2.0 3.0"
else
    echo "SKIP  OpenGL (no $GL_APP or no display)"
fi
echo "$PASSED passed, $FAILED failed"
[ "$FAILED" = 0 ]
