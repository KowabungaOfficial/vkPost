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

# run_app <name> <VKPOST_CONFIG> <expected top> <expected bottom> [expected log message] -- [app options]
run_app() {
    local name="$1" config="$2" top="$3" bottom="$4" expected="${5:-}"
    shift 5
    [ "${1:-}" = "--" ] && shift
    local log="$WORK/$name.log"
    VKPOST_CONFIG="$config" LD_PRELOAD="$PRELOAD" timeout 120 "$APP" --frames 6 --debug "$@" >"$log" 2>&1
    local problems
    problems="$(check_run "$name" $? "$log" "$expected")"
    local gotTop gotBottom
    gotTop="$(awk '/^pixel top/ { print $3 }' "$log")"
    gotBottom="$(awk '/^pixel bottom/ { print $3 }' "$log")"
    if [ -n "$top" ] && ! color_near "${gotTop:-x}" "$top"; then
        problems+="top is ${gotTop:-unknown}, expected $top; "
    fi
    if [ -n "$bottom" ] && ! color_near "${gotBottom:-x}" "$bottom"; then
        problems+="bottom is ${gotBottom:-unknown}, expected $bottom; "
    fi
    # EXPECT_CORNER: the expected color of the top left corner too
    local gotCorner
    gotCorner="$(awk '/^pixel corner/ { print $3 }' "$log")"
    if [ -n "${EXPECT_CORNER:-}" ] && ! color_near "${gotCorner:-x}" "$EXPECT_CORNER"; then
        problems+="corner is ${gotCorner:-unknown}, expected $EXPECT_CORNER; "
    fi
    if [ -z "$problems" ]; then pass "$name"; else fail "$name" "$problems"; fi
}

# the picture of the test programs, and with colorSaturation = 0
RED="204,51,51"
BLUE="51,51,204"
GRAY_TOP="84,84,84"
GRAY_BOTTOM="62,62,62"
GRAY="effects=color;colorSaturation=0"

echo "== contexts and ways of loading OpenGL"
for variant in "core:--profile core" "compat:--profile compat" "legacy:--profile legacy" "dlsym:--load dlsym" \
    "egl:--api egl" "egl-dlsym:--api egl --load dlsym" "egl-compat:--api egl --profile compat" \
    "fbo-bound:--fbo" "resize:--resize-at 3 --frames 8" "es:--api egl --profile es" \
    "es-multisampled:--api egl --profile es --samples 4"; do
    name="${variant%%:*}"
    read -r -a options <<<"${variant#*:}"
    run_app "passthrough-$name" "effects=none" "$RED" "$BLUE" "" -- "${options[@]}"
    run_app "gray-$name" "$GRAY" "$GRAY_TOP" "$GRAY_BOTTOM" "" -- "${options[@]}"
done
# a multisampled default framebuffer is resolved before the effects and drawn into afterwards
run_app "multisampled" "$GRAY" "$GRAY_TOP" "$GRAY_BOTTOM" "^samples 4" -- --api egl --samples 4

echo "== built-in effects"
LUT_CUBE="$WORK/invert.cube"
printf 'LUT_3D_SIZE 2\n1 1 1\n0 1 1\n1 0 1\n0 0 1\n1 1 0\n0 1 0\n1 0 0\n0 0 0\n' >"$LUT_CUBE"
run_app cas "effects=cas;casSharpness=1" "$RED" "$BLUE"
run_app dls "effects=dls" "$RED" "$BLUE"
run_app fxaa "effects=fxaa" "$RED" "$BLUE"
run_app smaa "effects=smaa" "$RED" "$BLUE"
run_app smaa-color "effects=smaa;smaaEdgeDetection=color" "$RED" "$BLUE"
run_app deband "effects=deband" "$RED" "$BLUE"
# the test program's halves are flat: sharpening keeps them, no grain and a vignette that starts in the corners too
run_app rcas "effects=rcas;rcasSharpness=1;rcasDenoise=true" "$RED" "$BLUE"
run_app grain-off "effects=grain;grainIntensity=0" "$RED" "$BLUE"
run_app grain "effects=grain;grainIntensity=0.6;grainColored=true" "" ""
run_app gpu-times "effects=cas:fxaa;showTimings=on" "" "" "GPU time"
run_app vignette-corners "effects=vignette;vignetteRadius=1" "$RED" "$BLUE"
EXPECT_CORNER="0,0,0" run_app vignette-black-corners "effects=vignette;vignetteStrength=1;vignetteRadius=0;vignetteSoftness=0.01" "" ""
run_app lut-invert "effects=lut;lutFile=$LUT_CUBE" "51,204,204" "204,204,51"
# the screen's profile: added after the effects, here the inverting LUT
run_app screenprofile "effects=none;screenProfile=$LUT_CUBE" "51,204,204" "204,204,51"
run_app screenprofile-after "effects=color;colorSaturation=0;screenProfile=$LUT_CUBE" "171,171,171" "193,193,193"
run_app screenprofile-broken "effects=cas;screenProfile=$WORK/missing.icc" "$RED" "$BLUE" 'effect "screenprofile" could not be loaded'
run_app chain "effects=smaa:cas:fxaa:dls:deband:color;colorSaturation=0" "$GRAY_TOP" "$GRAY_BOTTOM"
run_app missing-lut "effects=lut;lutFile=$WORK/missing.cube" "$RED" "$BLUE" 'effect "lut" could not be loaded'
run_app unknown-effect "effects=nothing" "$RED" "$BLUE" 'effect "nothing" could not be loaded'
run_app toggled-off "$GRAY;enableOnLaunch=false" "$RED" "$BLUE"
run_app nis "effects=nis;nisSharpness=1" "$RED" "$BLUE"
run_app hdrtonemap-sdr "effects=hdrtonemap;hdrPeakBrightness=400" "$RED" "$BLUE"
run_app low-latency "effects=cas;maxFrameLatency=1" "$RED" "$BLUE" "" -- --frames 12
run_app low-latency-2 "effects=color;colorSaturation=0;maxFrameLatency=2" "$GRAY_TOP" "$GRAY_BOTTOM" "" -- --frames 12
run_app colorblind-gray "effects=colorblind;colorblindType=achromatopsia;colorblindMode=simulate" "110,110,110" "78,78,78"
run_app colorblind-none "effects=colorblind;colorblindStrength=0" "$RED" "$BLUE"
run_app taa "effects=taa" "$RED" "$BLUE"
run_app cmaa2 "effects=cmaa2;cmaa2Quality=ultra" "$RED" "$BLUE"
# hud: the game's own picture in the areas of the config, the effects' everywhere else (what it finds by itself is tested by
# the effect tests: this picture stands still)
run_app hud "effects=color:hud;colorSaturation=0" "$GRAY_TOP" "$GRAY_BOTTOM"
run_app hud-areas "effects=color:hud:cas;colorSaturation=0;hudAreas=0,0,100,50" "$RED" "$GRAY_BOTTOM"
run_app hud-except "effects=color:hud;colorSaturation=0;hudAreas=0,50,100,50;hudExceptAreas=0,0,100,45" "$GRAY_TOP" "$BLUE"
run_app hud-bad-areas "effects=color:hud;colorSaturation=0;hudAreas=0,0,100" "$GRAY_TOP" "$GRAY_BOTTOM" "hudAreas: not an area"
run_app deband-options "effects=deband;debandThreshold=4;debandIterations=4" "$RED" "$BLUE"
run_app lut-strength "effects=lut;lutFile=$LUT_CUBE;lutStrength=0;lutDither=off" "$RED" "$BLUE"
run_app new-chain "effects=cmaa2:taa:nis:colorblind:color;colorblindStrength=0;colorSaturation=0" "$GRAY_TOP" "$GRAY_BOTTOM"
run_app autohdr-opengl "effects=autohdr:cas" "$RED" "$BLUE" "Auto HDR is for Vulkan games"
# fpsLimit: 20 frames at 20 fps take a second
start=$(date +%s%N)
run_app fps-limit "effects=cas;fpsLimit=20" "$RED" "$BLUE" "" -- --frames 21
ms=$(( ($(date +%s%N) - start) / 1000000 ))
if [ "$ms" -lt 950 ]; then fail "fps-limit-time" "20 frames at 20 fps took $ms ms"; else pass "fps-limit-time"; fi
run_app bypassed "$GRAY;bypassApps=vkpost-gl-test-app" "$RED" "$BLUE" "vkPost is bypassed"

echo "== programs in other languages"
# 0,5 instead of 0.5 in the shaders, and "i" without a capital "I" in the ReShade FX compiler
for language in de_DE tr_TR; do
    if locale -a 2>/dev/null | grep -qi "^$language\.utf-\?8$"; then
        VKPOST_TEST_LOCALE="$language.UTF-8" run_app "language-$language" \
            "effects=smaa:cas:fxaa:dls:deband:taa:cmaa2:nis:grain:vignette:color;grainIntensity=0;vignetteStrength=0;colorSaturation=0" "$GRAY_TOP" "$GRAY_BOTTOM"
        VKPOST_TEST_LOCALE="$language.UTF-8" run_app "language-$language-hud" "effects=color:hud:cas;colorSaturation=0;hudAreas=0,0,100,50" "$RED" "$GRAY_BOTTOM"
    else
        echo "-- skipping $language, which isn't installed (locale-gen $language.UTF-8)"
    fi
done

echo "== ReShade effects"
FX="$WORK/fx"
mkdir -p "$FX"
cat >"$FX/Common.fxh" <<'EOF'
texture BackBufferTex : COLOR;
sampler BackBuffer { Texture = BackBufferTex; };
void VS(uint id : SV_VertexID, out float4 position : SV_Position, out float2 texcoord : TEXCOORD)
{
    texcoord = float2((id == 2) ? 2.0 : 0.0, (id == 1) ? 2.0 : 0.0);
    position = float4(texcoord * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}
EOF
cat >"$FX/Identity.fx" <<'EOF'
#include "Common.fxh"
float4 PS(float4 position : SV_Position, float2 texcoord : TEXCOORD) : SV_Target { return tex2D(BackBuffer, texcoord); }
technique Identity { pass { VertexShader = VS; PixelShader = PS; } }
EOF
# the top of the screen is texcoord.y = 0 and SV_Position.y = 0, also through a render target of its own
cat >"$FX/Orientation.fx" <<'EOF'
#include "Common.fxh"
texture Half { Width = BUFFER_WIDTH; Height = BUFFER_HEIGHT; Format = RGBA8; };
sampler HalfSampler { Texture = Half; };
float4 PS1(float4 vpos : SV_Position, float2 texcoord : TEXCOORD) : SV_Target
{
    return vpos.y < BUFFER_HEIGHT / 2 ? float4(0.0, 1.0, 0.0, 1.0) : tex2D(BackBuffer, texcoord);
}
float4 PS2(float4 vpos : SV_Position, float2 texcoord : TEXCOORD) : SV_Target
{
    float4 c = tex2D(HalfSampler, texcoord);
    return texcoord.y < 0.5 ? c : c * float4(1.0, 1.0, 0.5, 1.0);
}
technique Orientation { pass { VertexShader = VS; PixelShader = PS1; RenderTarget = Half; } pass { VertexShader = VS; PixelShader = PS2; } }
EOF
cat >"$FX/Uniform.fx" <<'EOF'
#include "Common.fxh"
uniform float3 TestColor < ui_type = "color"; > = float3(0.0, 0.0, 1.0);
uniform bool TestEnable = false;
uniform float Timer < source = "timer"; >;
float4 PS(float4 position : SV_Position, float2 texcoord : TEXCOORD) : SV_Target
{
    return float4(TestEnable ? TestColor : float3(0.5, 0.5, 0.5), 1.0) + Timer * 0.0;
}
technique Uniform { pass { VertexShader = VS; PixelShader = PS; } }
EOF
# passes that write the back buffer see what earlier ones wrote; blending and sRGB writes
cat >"$FX/BackBufferPasses.fx" <<'EOF'
#include "Common.fxh"
float4 Half(float4 position : SV_Position, float2 texcoord : TEXCOORD) : SV_Target { return tex2D(BackBuffer, texcoord) * 0.5; }
float4 Add(float4 position : SV_Position, float2 texcoord : TEXCOORD) : SV_Target { return float4(0.1, 0.1, 0.1, 1.0); }
technique BackBufferPasses
{
    pass { VertexShader = VS; PixelShader = Half; }
    pass { VertexShader = VS; PixelShader = Half; }
    pass { VertexShader = VS; PixelShader = Add; BlendEnable = true; SrcBlend = ONE; DestBlend = ONE; }
}
EOF
cat >"$FX/Broken.fx" <<'EOF'
float4 PS(float4 p : SV_Position) : SV_Target { return oops; }
technique T { pass { PixelShader = PS; } }
EOF
# two techniques in one file, whose order shows (0.8 -> Half 0.4 -> Add 0.65; Add 1.0 -> Half 0.5)
cat >"$FX/Math.fx" <<'EOF'
#include "Common.fxh"
float4 HalfPS(float4 position : SV_Position, float2 texcoord : TEXCOORD) : SV_Target { return float4(tex2D(BackBuffer, texcoord).rgb * 0.5, 1.0); }
float4 AddPS(float4 position : SV_Position, float2 texcoord : TEXCOORD) : SV_Target { return float4(tex2D(BackBuffer, texcoord).rgb + 0.25, 1.0); }
technique Half { pass { VertexShader = VS; PixelShader = HalfPS; } }
technique Add { pass { VertexShader = VS; PixelShader = AddPS; } }
EOF
cat >"$FX/Defines.fx" <<'EOF'
#include "Common.fxh"
#ifndef TEST_RED
#define TEST_RED 0.0
#endif
#ifndef TEST_GREEN
#define TEST_GREEN 0.0
#endif
float4 PS(float4 position : SV_Position, float2 texcoord : TEXCOORD) : SV_Target { return float4(TEST_RED, TEST_GREEN, 0.0, 1.0); }
technique Defines { pass { VertexShader = VS; PixelShader = PS; } }
EOF
# ReShade presets, as ReShade writes them: TechniqueSorting decides the order of the techniques that are on
printf 'PreprocessorDefinitions=TEST_GREEN=1.0\r\nTechniques=Add@Math.fx,Half@Math.fx\r\nTechniqueSorting=Half@Math.fx,Add@Math.fx\r\n' >"$FX/order.ini"
printf 'Techniques=Add@Math.fx,Half@Math.fx\n' >"$FX/order2.ini"
printf 'Techniques=Uniform@Uniform.fx,Defines@Defines.fx\nPreprocessorDefinitions=TEST_GREEN=1.0\n[Uniform.fx]\nTestEnable=1\nTestColor=1.000000,0.500000,0.000000\n[Defines.fx]\nPreprocessorDefinitions=TEST_RED=1.0\n' >"$FX/settings.ini"
printf 'Techniques=Uniform@Uniform.fx\n[Uniform.fx]\nTestEnable=1\nTestColor=1.000000,0.500000,0.000000\n' >"$FX/uniform.ini"

run_app reshade-identity "effects=fx;fx=$FX/Identity.fx" "$RED" "$BLUE"
run_app reshade-first-technique "effects=fx;fx=$FX/Math.fx" "102,26,26" "26,26,102"
run_app reshade-chosen-technique "effects=fx;fx=Add@$FX/Math.fx" "255,115,115" "115,115,255"
# a built-in name set to a shader is the shader (SweetFX's Vignette.fx in configs from before the built-in vignette)
run_app reshade-named-like-builtin "effects=Vignette;Vignette=Add@$FX/Math.fx" "255,115,115" "115,115,255"

echo "== ReShade compute shaders, 1D and 3D textures, techniques that run once, passes that keep pixels"
# the shaders of tests/shaders: each technique shows one color if its feature works (Discard and Three: green left, red right)
SHADERS="$SRC_DIR/tests/shaders"
run_app compute-store "effects=fx;fx=Store@$SHADERS/Compute.fx" "0,0,255" "0,0,255"
run_app compute-render-compute-sample "effects=fx;fx=Invert@$SHADERS/Compute.fx" "0,255,255" "0,255,255"
run_app compute-3d-texture "effects=fx;fx=Volume@$SHADERS/Compute.fx" "0,255,0" "0,255,0"
run_app compute-group-shared-atomics "effects=fx;fx=Shared@$SHADERS/Compute.fx" "255,255,0" "255,255,0"
run_app compute-storage-mip-level "effects=fx;fx=Level@$SHADERS/Compute.fx" "255,0,255" "255,0,255"
run_app compute-reads-back-buffer "effects=fx;fx=Back@$SHADERS/Compute.fx" "0,255,255" "0,255,255"
run_app compute-uniforms "effects=fx;fx=Uniform@$SHADERS/Compute.fx;FillColor=0,0,1" "0,0,255" "0,0,255"
run_app compute-generated-mipmaps "effects=fx;fx=Mips@$SHADERS/Compute.fx" "0,255,0" "0,255,0"
run_app compute-runs-once "effects=fx;fx=$SHADERS/Once.fx" "0,255,0" "0,255,0" "runs the techniques Setup (once), Count" -- --frames 14
EXPECT_CORNER="0,255,0" run_app keep-discarded "effects=fx;fx=Discard@$SHADERS/Keep.fx" "255,0,0" "255,0,0"
run_app keep-blended "effects=fx;fx=Blend@$SHADERS/Keep.fx" "255,255,0" "255,255,0"
EXPECT_CORNER="0,255,0" run_app keep-three-writes "effects=fx;fx=Three@$SHADERS/Keep.fx" "255,0,0" "255,0,0"
run_app compute-storage-r8 "effects=fx;fx=Narrow@$SHADERS/Compute.fx" "255,0,0" "255,0,0"
run_app windows-include-paths "effects=fx;fx=$SHADERS/WindowsPaths.fx" "0,0,255" "0,0,255"
run_app 1d-textures "effects=fx;fx=$SHADERS/Texture1D.fx" "0,255,0" "0,255,0"
run_app compute-signed-thread-id "effects=fx;fx=SignedId@$SHADERS/Compute.fx" "0,0,255" "0,0,255"

echo "== depth (depthCapture = on)"
# the test program writes depth 0.25 at the top and 0.75 at the bottom; Depth.fx shows it as gray
DEPTH_FX="effects=fx;fx=$SHADERS/Depth.fx;depthCapture=on"
run_app depth-window "$DEPTH_FX" "64,64,64" "191,191,191" "depth capture: the depth buffer of the window" -- --depth window
run_app depth-framebuffer-object "$DEPTH_FX" "64,64,64" "191,191,191" "depth capture: the depth buffer of framebuffer object" -- --depth fbo
run_app depth-egl "$DEPTH_FX" "64,64,64" "191,191,191" "" -- --api egl --depth fbo
run_app depth-multisampled "$DEPTH_FX" "64,64,64" "191,191,191" "" -- --api egl --samples 4 --depth window
run_app depth-resize "$DEPTH_FX" "64,64,64" "191,191,191" "" -- --depth fbo --resize-at 3 --frames 8
run_app depth-fbo-bound "$DEPTH_FX" "64,64,64" "191,191,191" "" -- --depth fbo --fbo
# a program that clears the depth after it drew the scene (depthBeforeClear), like games do for a weapon or a HUD
for weapon in clear buffer corner query; do
    run_app "depth-weapon-$weapon-window" "$DEPTH_FX" "64,64,64" "191,191,191" "" -- --depth window --weapon "$weapon" --frames 30
    run_app "depth-weapon-$weapon-fbo" "$DEPTH_FX" "64,64,64" "191,191,191" "" -- --depth fbo --weapon "$weapon" --frames 30
done
run_app depth-weapon-egl "$DEPTH_FX" "64,64,64" "191,191,191" "the game clears its depth buffer before" -- --api egl --depth fbo --weapon clear --frames 30
run_app depth-weapon-dlsym "$DEPTH_FX" "64,64,64" "191,191,191" "" -- --load dlsym --depth fbo --weapon clear --frames 30
run_app depth-weapon-compat "$DEPTH_FX" "64,64,64" "191,191,191" "" -- --profile compat --depth window --weapon clear --frames 30
run_app depth-weapon-multisampled "$DEPTH_FX" "64,64,64" "191,191,191" "" -- --api egl --samples 4 --depth window --weapon clear --frames 30
run_app depth-weapon-resize "$DEPTH_FX" "64,64,64" "191,191,191" "" -- --depth fbo --weapon clear --frames 30 --resize-at 15
run_app depth-weapon-off "$DEPTH_FX;depthBeforeClear=off" "255,255,255" "255,255,255" "" -- --depth fbo --weapon clear --frames 30
run_app depth-off "effects=fx;fx=$SHADERS/Depth.fx" "0,0,0" "0,0,0" "" -- --depth fbo
run_app smaa-depth "effects=smaa;smaaEdgeDetection=depth;depthCapture=on" "$RED" "$BLUE" "" -- --depth fbo
run_app reshade-shader-by-name "effects=fx;fx=Add@Math.fx;reshadeIncludePath=$FX" "255,115,115" "115,115,255"
run_app reshade-missing-technique "effects=fx;fx=Nope@$FX/Math.fx" "$RED" "$BLUE" 'technique Nope not found'
run_app reshade-defines "effects=fx;fx=$FX/Defines.fx;reshadeDefines=TEST_RED=1.0,TEST_GREEN" "255,255,0" "255,255,0"
run_app reshade-preset-order "effects=p;p=$FX/order.ini;reshadeIncludePath=$FX" "166,89,89" "89,89,166"
run_app reshade-preset-order-techniques "effects=p;p=$FX/order2.ini;reshadeIncludePath=$FX" "128,57,57" "57,57,128"
run_app reshade-preset-settings "effects=p;p=$FX/settings.ini;reshadeIncludePath=$FX;TestColor=0,0,1" "255,255,0" "255,255,0"
run_app reshade-preset-uniforms "effects=p;p=$FX/uniform.ini;reshadeIncludePath=$FX;TestColor=0,0,1" "255,128,0" "255,128,0"
run_app reshade-preset-with-builtins "effects=color:p;p=$FX/order.ini;reshadeIncludePath=$FX;colorSaturation=0" "106,106,106" "95,95,95"
run_app reshade-preset-missing "effects=p;p=$FX/none.ini" "$RED" "$BLUE" "can't read the ReShade preset"
run_app reshade-orientation "effects=fx;fx=$FX/Orientation.fx" "0,255,0" "51,51,102"
run_app reshade-uniform-default "effects=fx;fx=$FX/Uniform.fx" "128,128,128" "128,128,128"
run_app reshade-uniform-config "effects=fx;fx=$FX/Uniform.fx;TestEnable=true;TestColor=1.0,0.5,0.0" "255,128,0" "255,128,0"
run_app reshade-back-buffer-passes "effects=fx;fx=$FX/BackBufferPasses.fx" "77,38,38" "38,38,77"
# (osd = off: the message about it, four lines long, would cover the pixel that is checked)
run_app reshade-broken "effects=fx;fx=$FX/Broken.fx;osd=off" "$RED" "$BLUE" 'effect "fx" could not be loaded'
run_app reshade-with-builtins "effects=cas:fx:color;fx=$FX/Identity.fx;colorSaturation=0" "$GRAY_TOP" "$GRAY_BOTTOM" "" -- --profile compat

echo "== OpenGL ES 3.2"
# the same runs in an OpenGL ES context (EGL): GLSL ES shaders, 1D textures as 2D ones, image formats, depth
ES_RUNS=(
    "cas|effects=cas;casSharpness=1|$RED|$BLUE|"
    "dls|effects=dls|$RED|$BLUE|"
    "fxaa|effects=fxaa|$RED|$BLUE|"
    "smaa|effects=smaa|$RED|$BLUE|"
    "smaa-color|effects=smaa;smaaEdgeDetection=color|$RED|$BLUE|"
    "deband|effects=deband|$RED|$BLUE|"
    "rcas|effects=rcas;rcasSharpness=1;rcasDenoise=true|$RED|$BLUE|"
    "grain-off|effects=grain;grainIntensity=0|$RED|$BLUE|"
    "vignette-corners|effects=vignette;vignetteRadius=1|$RED|$BLUE|"
    "lut-invert|effects=lut;lutFile=$LUT_CUBE|51,204,204|204,204,51|"
    "chain|effects=smaa:cas:fxaa:dls:deband:rcas:grain:vignette:color;colorSaturation=0;grainIntensity=0;vignetteRadius=1|$GRAY_TOP|$GRAY_BOTTOM|"
    "nis|effects=nis;nisSharpness=1|$RED|$BLUE|"
    "hdrtonemap|effects=hdrtonemap|$RED|$BLUE|"
    "low-latency|effects=cas;maxFrameLatency=1|$RED|$BLUE|"
    "colorblind-gray|effects=colorblind;colorblindType=achromatopsia;colorblindMode=simulate|110,110,110|78,78,78|"
    "taa|effects=taa|$RED|$BLUE|"
    "hud-areas|effects=color:hud:cas;colorSaturation=0;hudAreas=0,0,100,50|$RED|$GRAY_BOTTOM|"
    "cmaa2|effects=cmaa2|$RED|$BLUE|"
    "chain-multisampled|effects=smaa:cas:fxaa:dls:deband:color;colorSaturation=0|$GRAY_TOP|$GRAY_BOTTOM|--samples 4"
    "reshade-identity|effects=fx;fx=$FX/Identity.fx|$RED|$BLUE|"
    "reshade-orientation|effects=fx;fx=$FX/Orientation.fx|0,255,0|51,51,102|"
    "reshade-uniform-config|effects=fx;fx=$FX/Uniform.fx;TestEnable=true;TestColor=1.0,0.5,0.0|255,128,0|255,128,0|"
    "reshade-back-buffer-passes|effects=fx;fx=$FX/BackBufferPasses.fx|77,38,38|38,38,77|"
    "reshade-preset-order|effects=p;p=$FX/order.ini;reshadeIncludePath=$FX|166,89,89|89,89,166|"
    "compute-store|effects=fx;fx=Store@$SHADERS/Compute.fx|0,0,255|0,0,255|"
    "compute-render-compute-sample|effects=fx;fx=Invert@$SHADERS/Compute.fx|0,255,255|0,255,255|"
    "compute-3d-texture|effects=fx;fx=Volume@$SHADERS/Compute.fx|0,255,0|0,255,0|"
    "compute-group-shared-atomics|effects=fx;fx=Shared@$SHADERS/Compute.fx|255,255,0|255,255,0|"
    "compute-storage-mip-level|effects=fx;fx=Level@$SHADERS/Compute.fx|255,0,255|255,0,255|"
    "compute-reads-back-buffer|effects=fx;fx=Back@$SHADERS/Compute.fx|0,255,255|0,255,255|"
    "compute-uniforms|effects=fx;fx=Uniform@$SHADERS/Compute.fx;FillColor=0,0,1|0,0,255|0,0,255|"
    "compute-generated-mipmaps|effects=fx;fx=Mips@$SHADERS/Compute.fx|0,255,0|0,255,0|"
    "compute-runs-once|effects=fx;fx=$SHADERS/Once.fx|0,255,0|0,255,0|--frames 14"
    "keep-blended|effects=fx;fx=Blend@$SHADERS/Keep.fx|255,255,0|255,255,0|"
    "compute-storage-r8|effects=fx;fx=Narrow@$SHADERS/Compute.fx|255,0,0|255,0,0|"
    "1d-textures|effects=fx;fx=$SHADERS/Texture1D.fx|0,255,0|0,255,0|"
    "compute-signed-thread-id|effects=fx;fx=SignedId@$SHADERS/Compute.fx|0,0,255|0,0,255|"
    "depth-window|$DEPTH_FX|64,64,64|191,191,191|--depth window"
    "depth-framebuffer-object|$DEPTH_FX|64,64,64|191,191,191|--depth fbo"
    "depth-multisampled|$DEPTH_FX|64,64,64|191,191,191|--depth window --samples 4"
    "depth-weapon-window|$DEPTH_FX|64,64,64|191,191,191|--depth window --weapon clear --frames 30"
    "depth-weapon-fbo|$DEPTH_FX|64,64,64|191,191,191|--depth fbo --weapon buffer --frames 30"
    "smaa-depth|effects=smaa;smaaEdgeDetection=depth;depthCapture=on|$RED|$BLUE|--depth fbo"
)
for entry in "${ES_RUNS[@]}"; do
    IFS='|' read -r name config top bottom extra <<<"$entry"
    read -r -a options <<<"$extra"
    run_app "es-$name" "$config" "$top" "$bottom" "" -- --api egl --profile es "${options[@]}"
done
EXPECT_CORNER="0,255,0" run_app es-keep-discarded "effects=fx;fx=Discard@$SHADERS/Keep.fx" "255,0,0" "255,0,0" "" -- --api egl --profile es
run_app es-gpu-times "effects=cas:fxaa;showTimings=on" "" "" "GPU time" -- --api egl --profile es
# drivers without the optional extensions: no texture views, sRGB writes always on, no clip control, no timer
# queries, storages only in the core formats
ES_BARE="GL_EXT_sRGB_write_control,GL_OES_texture_view,GL_EXT_texture_view,GL_EXT_clip_control,GL_EXT_disjoint_timer_query,GL_NV_image_formats,GL_EXT_texture_norm16"
for entry in "${ES_RUNS[@]}"; do
    IFS='|' read -r name config top bottom extra <<<"$entry"
    case "$name" in chain | lut-invert | reshade-orientation | compute-store | 1d-textures | depth-framebuffer-object) ;; *) continue ;; esac
    read -r -a options <<<"$extra"
    VKPOST_GL_HIDE_EXTENSIONS="$ES_BARE" run_app "es-bare-$name" "$config" "$top" "$bottom" "" -- --api egl --profile es "${options[@]}"
done
VKPOST_GL_HIDE_EXTENSIONS="$ES_BARE" run_app es-bare-storage-r8 "effects=fx;fx=Narrow@$SHADERS/Compute.fx" "$RED" "$BLUE" \
    "in a format that this OpenGL ES driver can't store to" -- --api egl --profile es
VKPOST_GL_HIDE_EXTENSIONS="$ES_BARE" run_app es-bare-gpu-times "effects=cas;showTimings=on" "$RED" "$BLUE" "" -- --api egl --profile es

echo "== programs that draw only what changed (buffer age, like browsers and compositors)"
# the effects would be put on the picture again and again (half the saturation every frame); the buffer age is 0 with
# them, so the program draws everything, and the real age without them
for variant in "egl:--api egl" "egl-es:--api egl --profile es" "egl-compat:--api egl --profile compat"; do
    name="${variant%%:*}"
    read -r -a options <<<"${variant#*:}"
    run_app "buffer-age-$name" "effects=color;colorSaturation=0.5" "144,67,67" "57,57,133" "" -- --partial --frames 8 "${options[@]}"
    if ! grep -q '^buffer age 0$' "$WORK/buffer-age-$name.log"; then
        if grep -q 'buffer age unsupported' "$WORK/buffer-age-$name.log"; then
            echo "      (this driver has no buffer age)"
        else
            fail "buffer-age-$name-reported" "$(grep '^buffer age' "$WORK/buffer-age-$name.log")"
        fi
    fi
done
run_app buffer-age-bypassed "effects=color;colorSaturation=0.5;bypass=on" "$RED" "$BLUE" "" -- --partial --frames 8 --api egl
if grep -q '^buffer age 0$' "$WORK/buffer-age-bypassed.log"; then
    fail buffer-age-bypassed-real "the buffer age is 0 with vkPost bypassed"
fi

echo "== controls"
# png_pixel <file> <x> <y>: "r,g,b"
png_pixel() {
    convert "$1" -colorspace sRGB -format "%[fx:int(255*p{$2,$3}.r+0.5)],%[fx:int(255*p{$2,$3}.g+0.5)],%[fx:int(255*p{$2,$3}.b+0.5)]" info: 2>/dev/null
}

# keys from outside: the program runs a few seconds
interactive() {
    local name="$1" config="$2"
    shift 2
    local log="$WORK/$name.log"
    VKPOST_CONFIG="$config" LD_PRELOAD="$PRELOAD" timeout 120 "$APP" --frames 80 --wait-ms 50 --debug "$@" >"$log" 2>&1 &
    APP_PID=$!
    sleep 1.5
}

key() {
    xdotool keydown "$1"
    sleep 0.3
    xdotool keyup "$1"
}

# waits for the program, its exit code in CODE
finish() {
    wait "$APP_PID"
    CODE=$?
}

interactive toggle-key "$GRAY;toggleKey=Home"
key Home
finish
problems="$(check_run toggle-key "$CODE" "$WORK/toggle-key.log" "effects off")"
color_near "$(awk '/^pixel top/ { print $3 }' "$WORK/toggle-key.log")" "$RED" || problems+="effects still on; "
if [ -z "$problems" ]; then pass toggle-key; else fail toggle-key "$problems"; fi

SHOTS="$WORK/screenshots"
interactive screenshot-key "$GRAY;screenshotKey=F12;screenshotDir=$SHOTS;screenshotOriginal=on"
key F12
finish
problems="$(check_run screenshot-key "$CODE" "$WORK/screenshot-key.log" "screenshot saved")"
shot="$(ls "$SHOTS"/*.png 2>/dev/null | grep -v _original | head -n1)"
original="$(ls "$SHOTS"/*_original.png 2>/dev/null | head -n1)"
if [ -z "$shot" ] || [ -z "$original" ]; then
    problems+="screenshots missing; "
else
    color_near "$(png_pixel "$shot" 160 60)" "$GRAY_TOP" || problems+="screenshot top is $(png_pixel "$shot" 160 60); "
    color_near "$(png_pixel "$shot" 8 8)" "255,255,255" || problems+="screenshot is not top down; "
    color_near "$(png_pixel "$original" 160 180)" "$BLUE" || problems+="original screenshot bottom is $(png_pixel "$original" 160 180); "
fi
if [ -z "$problems" ]; then pass screenshot-key; else fail screenshot-key "$problems"; fi

# the before/after view, with the message at launch: screenshots show the view but not the message
SPLIT_SHOTS="$WORK/split"
interactive split-view "$GRAY;splitViewOnLaunch=on;osdOnLaunch=on;screenshotAtFrame=3;screenshotDir=$SPLIT_SHOTS" --size 640x480
sleep 0.5
shot vkpost-gl-test "$WORK/split-window.png"
finish
problems="$(check_run split-view "$CODE" "$WORK/split-view.log" "vkPost [0-9.]*: color")"
shot="$(ls "$SPLIT_SHOTS"/*.png 2>/dev/null | head -n1)"
if [ -z "$shot" ]; then
    problems+="no screenshot; "
else
    color_near "$(png_pixel "$shot" 160 120)" "$RED" || problems+="left half is $(png_pixel "$shot" 160 120), not the original; "
    color_near "$(png_pixel "$shot" 480 120)" "$GRAY_TOP" || problems+="right half is $(png_pixel "$shot" 480 120); "
    # the divider: vkPost's red between two white edges
    color_near "$(png_pixel "$shot" 320 120)" "164,30,34" || problems+="no divider ($(png_pixel "$shot" 320 120)); "
    color_near "$(png_pixel "$shot" 319 120)" "247,236,237" || problems+="no white edge on the divider ($(png_pixel "$shot" 319 120)); "
    color_near "$(png_pixel "$shot" 20 20)" "$RED" || problems+="the message is in the screenshot; "
fi
# the message box at the top left of the window
[ -f "$WORK/split-window.png" ] && ! color_near "$(png_pixel "$WORK/split-window.png" 16 16)" "$RED" || problems+="no message on screen; "
if [ -z "$problems" ]; then pass split-view; else fail split-view "$problems"; fi

# presets and reloading when the config file changes
cat >"$WORK/presets.conf" <<'EOF'
effects = color
colorSaturation = 0
presetKey = F10
[none]
effects = none
EOF
VKPOST_CONFIG_FILE="$WORK/presets.conf" interactive presets ""
key F10
sleep 1
printf 'effects = color\ncolorSaturation = 0\npresetKey = F10\n[none]\neffects = cas\n' >"$WORK/presets.conf"
sleep 2
finish
problems="$(check_run presets "$CODE" "$WORK/presets.log" "preset none: no effects")"
grep -q "config reloaded \[none\]: cas" "$WORK/presets.log" || problems+="no reload; "
color_near "$(awk '/^pixel top/ { print $3 }' "$WORK/presets.log")" "$RED" || problems+="preset not applied; "
if [ -z "$problems" ]; then pass presets; else fail presets "$problems"; fi

# depthCapture turned on in the config file while the program runs: in OpenGL it needs no restart
printf 'effects = fx\nfx = %s\ndepthCapture = off\n' "$SHADERS/Depth.fx" >"$WORK/depth.conf"
VKPOST_CONFIG_FILE="$WORK/depth.conf" interactive depth-live-reload "" --depth fbo
printf 'effects = fx\nfx = %s\ndepthCapture = on\n' "$SHADERS/Depth.fx" >"$WORK/depth.conf"
sleep 2
finish
problems="$(check_run depth-live-reload "$CODE" "$WORK/depth-live-reload.log" "config reloaded")"
color_near "$(awk '/^pixel top/ { print $3 }' "$WORK/depth-live-reload.log")" "64,64,64" || problems+="no depth after the reload; "
if [ -z "$problems" ]; then pass depth-live-reload; else fail depth-live-reload "$problems"; fi

echo "== control from outside (vkpost status, toggle, preset, ...)"
# the game's folder in <cache>/vkPost/control: vkpost sends commands there and reads what it shows
export XDG_CACHE_HOME="$WORK/cache"
printf 'effects = color\ncolorSaturation = 0\n[warm]\neffects = cas\n[cold]\neffects = none\n' >"$WORK/control.conf"
VKPOST_CONFIG_FILE="$WORK/control.conf" interactive remote-control ""
problems=""
status="$(sh "$LAUNCHER" status 2>&1)"
case "$status" in
    "vkpost-gl-test-app (OpenGL, pid "*"): effects on, preset default (presets: warm, cold), effects: color") ;;
    *) problems+="status before: $status; " ;;
esac
sh "$LAUNCHER" toggle >>"$WORK/remote-control-cli.log" 2>&1 || problems+="toggle failed; "
sh "$LAUNCHER" status | grep -q "effects off" || problems+="toggle didn't turn the effects off; "
sh "$LAUNCHER" preset cold --app VKPOST-GL-TEST-APP >>"$WORK/remote-control-cli.log" 2>&1 || problems+="preset cold failed; "
sh "$LAUNCHER" status | grep -q "preset cold" || problems+="not on the preset cold: $(sh "$LAUNCHER" status); "
sh "$LAUNCHER" split on >>"$WORK/remote-control-cli.log" 2>&1 && sh "$LAUNCHER" status | grep -q "before/after view" || problems+="split; "
sh "$LAUNCHER" split off >>"$WORK/remote-control-cli.log" 2>&1
sh "$LAUNCHER" preset warm >>"$WORK/remote-control-cli.log" 2>&1
sh "$LAUNCHER" on >>"$WORK/remote-control-cli.log" 2>&1
sh "$LAUNCHER" status | grep -q "effects on, preset warm (presets: warm, cold), effects: cas" || problems+="not on with warm: $(sh "$LAUNCHER" status); "
sh "$LAUNCHER" toggle --app other 2>&1 | grep -q "no game called other" || problems+="--app other didn't fail; "
sh "$LAUNCHER" preset >/dev/null 2>&1 # the next one: cold
sh "$LAUNCHER" preset nope >/dev/null 2>&1 # not one of them: a message, nothing else
finish
problems+="$(check_run remote-control "$CODE" "$WORK/remote-control.log" "no preset nope")"
color_near "$(awk '/^pixel top/ { print $3 }' "$WORK/remote-control.log")" "$RED" || problems+="the preset cold (no effects) wasn't on at the end; "
[ -z "$(ls -A "$XDG_CACHE_HOME/vkPost/control" 2>/dev/null)" ] || problems+="the control folder is still there; "
sh "$LAUNCHER" status 2>&1 | grep -q "no game with vkPost is running" || problems+="status after the end; "
if [ -z "$problems" ]; then pass remote-control; else fail remote-control "$problems"; fi

# the Steam Deck plugin's backend (decky/main.py), with a stand-in for Decky, controls the game the same way
if command -v python3 >/dev/null; then
    export XDG_CACHE_HOME="$WORK/deck-home/.cache"
    VKPOST_CONFIG_FILE="$WORK/control.conf" interactive decky-backend ""
    python3 "$SRC_DIR/tests/decky_backend_test.py" --live "$WORK/deck-home" off "preset cold" "split on" "split off" on \
        >"$WORK/decky-backend-cli.log" 2>&1
    backend=$?
    finish
    problems="$(check_run decky-backend "$CODE" "$WORK/decky-backend.log")"
    [ "$backend" = 0 ] || problems+="the backend's commands weren't taken: $(tail -n 3 "$WORK/decky-backend-cli.log"); "
    grep -q "^off: .*'effects': False" "$WORK/decky-backend-cli.log" || problems+="off; "
    grep -q "^preset cold: .*'preset': 'cold'" "$WORK/decky-backend-cli.log" || problems+="preset; "
    grep -q "^split on: .*'split': True" "$WORK/decky-backend-cli.log" || problems+="split on; "
    grep -q "^on: .*'effects': True.*'split': False" "$WORK/decky-backend-cli.log" || problems+="split off/on; "
    # the preset cold has no effects
    color_near "$(awk '/^pixel top/ { print $3 }' "$WORK/decky-backend.log")" "$RED" || problems+="picture; "
    if [ -z "$problems" ]; then pass decky-backend; else fail decky-backend "$problems"; fi
    export XDG_CACHE_HOME="$WORK/cache"
else
    echo "SKIP  decky-backend (no python3)"
fi

# a game that was killed leaves its folder; the next vkpost command removes it (its lock is free)
VKPOST_CONFIG_FILE="$WORK/control.conf" interactive remote-control-killed ""
# APP_PID is timeout's; the program is its child
pkill -KILL -P "$APP_PID" 2>/dev/null
wait "$APP_PID" 2>/dev/null
problems=""
[ -n "$(ls -A "$XDG_CACHE_HOME/vkPost/control" 2>/dev/null)" ] || problems+="no folder left behind to test with; "
sh "$LAUNCHER" status 2>&1 | grep -q "no game with vkPost is running" || problems+="the killed game is listed; "
[ -z "$(ls -A "$XDG_CACHE_HOME/vkPost/control" 2>/dev/null)" ] || problems+="its folder wasn't removed; "
if [ -z "$problems" ]; then pass remote-control-killed; else fail remote-control-killed "$problems"; fi

# settings changed while the game runs: vkpost set (a wrong value is refused), settings, save into the config file
SETTINGS_CONF="$WORK/settings/vkPost.conf"
mkdir -p "$WORK/settings"
printf 'effects = color\ncolorContrast = 1.0 # my contrast\n' >"$SETTINGS_CONF"
VKPOST_CONFIG_FILE="$SETTINGS_CONF" interactive live-settings "" --frames 120
problems=""
sh "$LAUNCHER" set colorSaturation=0 >>"$WORK/live-settings-cli.log" 2>&1 || problems+="set failed; "
sh "$LAUNCHER" settings 2>&1 | grep -q "colorSaturation = 0  (0 to 2)  \[changed, not saved\]" ||
    problems+="vkpost settings: $(sh "$LAUNCHER" settings 2>&1 | tr '\n' ' '); "
sh "$LAUNCHER" set colorSaturation=nonsense >>"$WORK/live-settings-cli.log" 2>&1
grep -q colorSaturation "$SETTINGS_CONF" && problems+="saved before vkpost save; "
sh "$LAUNCHER" save >>"$WORK/live-settings-cli.log" 2>&1 || problems+="save failed; "
sleep 0.3
finish
problems+="$(check_run live-settings "$CODE" "$WORK/live-settings.log" "set: colorSaturation = nonsense: not a number")"
grep -q "saved 1 setting to $SETTINGS_CONF" "$WORK/live-settings.log" || problems+="no message about saving; "
[ "$(cat "$SETTINGS_CONF")" = "$(printf 'effects = color\ncolorContrast = 1.0 # my contrast\ncolorSaturation = 0')" ] ||
    problems+="the config is now: $(tr '\n' '|' <"$SETTINGS_CONF"); "
color_near "$(awk '/^pixel top/ { print $3 }' "$WORK/live-settings.log")" "$GRAY_TOP" || problems+="not gray at the end; "
if [ -z "$problems" ]; then pass live-settings; else fail live-settings "$problems"; fi

# the settings menu: colorSaturation is the fourth setting of color; Shift+Left ten times takes it from 1 to 0, Enter saves
printf 'effects = color\n' >"$SETTINGS_CONF"
# (short presses: a key held for half a second repeats)
tap() {
    xdotool keydown "$1"
    sleep 0.2
    xdotool keyup "$1"
    sleep 0.15
}
VKPOST_LOG_LEVEL=debug VKPOST_CONFIG_FILE="$SETTINGS_CONF" interactive settings-menu "menuKey=F9" --frames 260
tap F9
for _ in 1 2 3; do tap Down; done
xdotool keydown Shift_L
for _ in $(seq 10); do tap Left; done
xdotool keyup Shift_L
tap Return
sleep 0.5
tap F9
finish
problems="$(check_run settings-menu "$CODE" "$WORK/settings-menu.log" "saved 1 setting to")"
grep -q "^colorSaturation = 0$" "$SETTINGS_CONF" || problems+="the config is now: $(tr '\n' '|' <"$SETTINGS_CONF"); "
grep -q "> colorSaturation" "$WORK/settings-menu.log" || problems+="the menu didn't show colorSaturation selected; "
color_near "$(awk '/^pixel top/ { print $3 }' "$WORK/settings-menu.log")" "$GRAY_TOP" || problems+="not gray at the end; "
if [ -z "$problems" ]; then pass settings-menu; else fail settings-menu "$problems"; fi

echo "== RetroArch shader presets (librashader)"
RETROARCH="$SRC_DIR/tests/shaders/retroarch"
if librashader_installed; then
    # invert.slangp inverts the picture; two-passes.slangp copies it at half the size, then mixes it halfway with its inverse
    run_app retroarch-invert "effects=crt;crt=$RETROARCH/invert.slangp" "51,204,204" "204,204,51" ""
    run_app retroarch-invert-compat "effects=crt;crt=$RETROARCH/invert.slangp" "51,204,204" "204,204,51" "" -- --profile compat
    run_app retroarch-invert-egl "effects=crt;crt=$RETROARCH/invert.slangp" "51,204,204" "204,204,51" "" -- --api egl
    run_app retroarch-invert-legacy "effects=crt;crt=$RETROARCH/invert.slangp" "51,204,204" "204,204,51" "" -- --profile legacy
    run_app retroarch-invert-fbo-bound "effects=crt;crt=$RETROARCH/invert.slangp" "51,204,204" "204,204,51" "" -- --fbo
    run_app retroarch-two-passes "effects=crt;crt=$RETROARCH/two-passes.slangp" "128,128,128" "128,128,128" ""
    run_app retroarch-in-a-chain "effects=crt:color;crt=$RETROARCH/invert.slangp;colorSaturation=0" "171,171,171" "193,193,193" ""
    # a preset named relative to retroarchShaderPath
    run_app retroarch-shader-path "effects=crt;crt=invert.slangp;retroarchShaderPath=/nonexistent:$RETROARCH" "51,204,204" "204,204,51" ""
    # fill.slangp fills the picture with the color its parameters say (gray), or with its texture's (magenta)
    run_app retroarch-parameters "effects=crt;crt=$RETROARCH/fill.slangp;crt.FILL_RED=1;crt.FILL_GREEN=0;crt.FILL_BLUE=0" "255,0,0" "255,0,0" ""
    run_app retroarch-parameters-plain "effects=crt;crt=$RETROARCH/fill.slangp;crt.FILL_RED=0;FILL_GREEN=1;crt.FILL_BLUE=1" "0,255,255" "0,255,255" ""
    # a resize builds the chain again: what librashader left of the old one (its texture, programs, buffers) is deleted
    VKPOST_LOG_LEVEL=debug run_app retroarch-texture-resize "effects=crt;crt=$RETROARCH/fill.slangp;crt.FILL_FROM_LUT=1" "255,0,255" "255,0,255" \
        "OpenGL objects librashader left" -- --resize-at 3 --frames 8
    # what can't work is skipped with a message, the game goes on with the other effects
    run_app retroarch-es "effects=crt;crt=$RETROARCH/invert.slangp" "$RED" "$BLUE" "RetroArch shaders don't work in OpenGL ES games" -- --api egl --profile es
    run_app retroarch-missing-preset "effects=crt:color;crt=nowhere/none.slangp;colorSaturation=0" "$GRAY_TOP" "$GRAY_BOTTOM" \
        "RetroArch shader preset nowhere/none.slangp not found"
    printf 'shaders = 1\nshader0 = missing.slang\n' >"$WORK/broken.slangp"
    run_app retroarch-broken-preset "effects=crt;crt=$WORK/broken.slangp" "$RED" "$BLUE" 'effect "crt" could not be loaded'
    if ! ldconfig -p 2>/dev/null | grep -q 'librashader\.so'; then
        LD_LIBRARY_PATH="" run_app retroarch-no-library "effects=crt;crt=$RETROARCH/invert.slangp" "$RED" "$BLUE" \
            "RetroArch shaders need librashader, which isn't installed"
    fi

    # parameters changed while the game runs: vkpost set, settings, reset
    interactive retroarch-live "effects=crt;crt=$RETROARCH/fill.slangp" --frames 120
    problems=""
    sh "$LAUNCHER" set crt.FILL_RED=0 >>"$WORK/retroarch-live-cli.log" 2>&1 || problems+="set failed; "
    sh "$LAUNCHER" settings 2>&1 | grep -q "crt.FILL_RED = 0 .*\[changed, not saved\]" ||
        problems+="vkpost settings: $(sh "$LAUNCHER" settings 2>&1 | tr '\n' ' '); "
    sh "$LAUNCHER" set crt.FILL_BLUE=1 >>"$WORK/retroarch-live-cli.log" 2>&1 || problems+="set failed; "
    sh "$LAUNCHER" set crt.FILL_GREEN=nonsense >>"$WORK/retroarch-live-cli.log" 2>&1
    finish
    problems+="$(check_run retroarch-live "$CODE" "$WORK/retroarch-live.log" "isn't a value for crt.FILL_GREEN")"
    color_near "$(awk '/^pixel top/ { print $3 }' "$WORK/retroarch-live.log")" "0,128,255" ||
        problems+="the color at the end is $(awk '/^pixel top/ { print $3 }' "$WORK/retroarch-live.log"); "
    if [ -z "$problems" ]; then pass retroarch-live; else fail retroarch-live "$problems"; fi

    # real presets, when RETROARCH_SLANG_SHADERS names a copy of https://github.com/libretro/slang-shaders
    for preset in crt/crt-royale.slangp crt/crt-lottes.slangp crt/zfast-crt.slangp crt/crt-geom.slangp ntsc/ntsc-256px-svideo.slangp; do
        [ -n "${RETROARCH_SLANG_SHADERS:-}" ] && [ -f "$RETROARCH_SLANG_SHADERS/$preset" ] || continue
        name="$(basename "$preset" .slangp)"
        run_app "retroarch-$name" "effects=crt;crt=$preset;retroarchShaderPath=$RETROARCH_SLANG_SHADERS" "" "" ""
    done
elif [ -n "${LIBRASHADER_REQUIRED:-}" ]; then
    fail retroarch "librashader not found (LD_LIBRARY_PATH=${LD_LIBRARY_PATH:-})"
else
    echo "SKIP  RetroArch shaders (librashader isn't installed)"
fi

# remoteControl = off: no folder
VKPOST_CONFIG_FILE="$WORK/control.conf" VKPOST_CONFIG="remoteControl=off" LD_PRELOAD="$PRELOAD" timeout 120 "$APP" --frames 6 \
    --debug >"$WORK/remote-control-off.log" 2>&1
problems="$(check_run remote-control-off $? "$WORK/remote-control-off.log")"
[ -z "$(ls -A "$XDG_CACHE_HOME/vkPost/control" 2>/dev/null)" ] || problems+="a folder with remoteControl = off; "
if [ -z "$problems" ]; then pass remote-control-off; else fail remote-control-off "$problems"; fi
unset XDG_CACHE_HOME

echo "== stress: threads with contexts of their own, framebuffer objects and depth formats, resizes, new contexts"
# tests/gl/gl_stress_test.c: 6 threads draw and swap at once into framebuffer objects made anew every 5 frames (every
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
        # With the sanitizers only one API has all of them: everything is much slower there
        extras=("frameGeneration=3" "frameGeneration=adaptive" "bfi=on;bfiFrames=2" "crtBeam=on")
        extra_frames=40
        if [ -n "${SANITIZER_PRELOAD:-}" ]; then
            extra_frames=20
            [ "$profile" = es ] && extras=("frameGeneration=3")
        fi
        for extra in "${extras[@]}"; do
            stress "stress-$profile-${extra%%[=;]*}-${extra##*=}" "effects=color;osd=off;$extra;upscale=fsr;renderScale=0.5" \
                "" --threads 3 --frames "$extra_frames" --profile "$profile" --resize --context-churn
        done
        stress "stress-$profile-generated-hud-supersampling" "effects=color:hud;osd=off;frameGeneration=on;supersampling=1.5" \
            "" --threads 3 --frames "$extra_frames" --profile "$profile" --resize --context-churn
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
else
    echo "== skipping the stress test (vkpost-gl-stress-test not built)"
fi

echo "== vkpost shaders (without downloading)"
problems=""
SHADER_DIR="$WORK/shaders"
mkdir -p "$SHADER_DIR/SweetFX/Shaders"
printf 'name=SweetFX\nrepository=https://github.com/CeeJayDK/SweetFX\ncommit=0000\n' >"$SHADER_DIR/SweetFX/.vkpost-collection"
list="$(sh "$LAUNCHER" shaders list --dir "$SHADER_DIR")"
echo "$list" | grep -q "^reshade-shaders " || problems+="list has no reshade-shaders; "
echo "$list" | grep -A1 "^SweetFX " | grep -q "vkpost shaders update has a newer version" || problems+="list doesn't see the old SweetFX; "
sh "$LAUNCHER" shaders install --dir "$SHADER_DIR" nothing 2>&1 | grep -q "no collection nothing" || problems+="an unknown name was accepted; "
sh "$LAUNCHER" shaders remove --dir "$SHADER_DIR" ../SweetFX >/dev/null 2>&1 && problems+="remove took a path; "
sh "$LAUNCHER" shaders remove --dir "$SHADER_DIR" SweetFX | grep -q "removed SweetFX" && [ ! -e "$SHADER_DIR/SweetFX" ] || problems+="remove; "
if [ -z "$problems" ]; then pass shaders-cli; else fail shaders-cli "$problems"; fi

echo "== vkpost shaders with downloads that fail, overlap or are stopped (a curl that serves a local archive)"
problems=""
FAKE="$WORK/fake-downloads"
mkdir -p "$FAKE/bin" "$FAKE/good/collection-0000/Shaders" "$FAKE/good/collection-0000/Textures" "$FAKE/bad/collection-0000/Other"
echo "// ReShade.fxh" >"$FAKE/good/collection-0000/Shaders/ReShade.fxh"
echo "texture" >"$FAKE/good/collection-0000/Textures/Texture.png"
echo "license" >"$FAKE/good/collection-0000/LICENSE"
echo "other" >"$FAKE/bad/collection-0000/Other/file"
tar -czf "$FAKE/good.tar.gz" -C "$FAKE/good" collection-0000
tar -czf "$FAKE/noshaders.tar.gz" -C "$FAKE/bad" collection-0000
head -c 5000 /dev/urandom >"$FAKE/corrupt.tar.gz"
# curl -fsSL --retry 2 -o FILE URL, from $FAKE_DIR: FAKE_CURL = good, fail, partial, corrupt or noshaders
printf '%s\n' '#!/bin/sh' 'out=""' \
    'while [ $# -gt 0 ]; do case "$1" in -o) out="$2"; shift 2 ;; *) shift ;; esac; done' \
    '[ -n "${FAKE_DELAY:-}" ] && sleep "$FAKE_DELAY"' \
    'case "${FAKE_CURL:-good}" in' \
    '    fail) exit 22 ;;' \
    '    partial) head -c 100 "$FAKE_DIR/good.tar.gz" >"$out"; exit 18 ;;' \
    '    *) cp "$FAKE_DIR/${FAKE_CURL:-good}.tar.gz" "$out" ;;' \
    'esac' >"$FAKE/bin/curl"
chmod +x "$FAKE/bin/curl"
fake_shaders() { FAKE_DIR="$FAKE" PATH="$FAKE/bin:$PATH" sh "$LAUNCHER" shaders "$@"; }
SHADER_DIR="$WORK/shaders with spaces"
collection_ok() { [ "$(ls -A "$SHADER_DIR/$1" 2>/dev/null | tr '\n' ' ')" = ".vkpost-collection LICENSE Shaders Textures " ]; }
for mode in fail partial corrupt noshaders; do
    FAKE_CURL=$mode fake_shaders install --dir "$SHADER_DIR" SweetFX >"$WORK/shaders-$mode.log" 2>&1 && problems+="$mode: exit code 0; "
    [ -z "$(ls -A "$SHADER_DIR" 2>/dev/null | grep -v '^\.lock$')" ] || problems+="$mode left $(ls -A "$SHADER_DIR" | tr '\n' ' '); "
done
fake_shaders install --dir "$SHADER_DIR" SweetFX >"$WORK/shaders-good.log" 2>&1 || problems+="install failed; "
collection_ok SweetFX && collection_ok reshade-shaders || problems+="install: $(ls -A "$SHADER_DIR" | tr '\n' ' '); "
FAKE_CURL=corrupt fake_shaders install --dir "$SHADER_DIR" SweetFX >/dev/null 2>&1 && problems+="a broken update said it worked; "
collection_ok SweetFX || problems+="a broken update removed the old version; "
# 6 at once: one after the other, none renamed into another
pids=""
for i in 1 2 3 4 5 6; do
    FAKE_DELAY="0.$((i % 3))" fake_shaders install --dir "$SHADER_DIR" reshade-shaders SweetFX >"$WORK/shaders-at-once-$i.log" 2>&1 &
    pids="$pids $!"
done
for pid in $pids; do wait "$pid" || problems+="an install at the same time failed; "; done
collection_ok SweetFX && collection_ok reshade-shaders || problems+="at the same time: $(ls -A "$SHADER_DIR"/* | tr '\n' ' '); "
# stopped while downloading: nothing left behind, the installed version stays
FAKE_DELAY=2 FAKE_DIR="$FAKE" PATH="$FAKE/bin:$PATH" sh "$LAUNCHER" shaders install --dir "$SHADER_DIR" SweetFX >/dev/null 2>&1 &
pid=$!
sleep 0.7
kill -TERM "$pid" 2>/dev/null
wait "$pid" 2>/dev/null
ls -A "$SHADER_DIR" | grep -q '^\.download' && problems+="a stopped install left its download; "
collection_ok SweetFX || problems+="a stopped install removed SweetFX; "
fake_shaders install --dir "" SweetFX >/dev/null 2>&1 && problems+="an empty --dir was taken; "
if [ -z "$problems" ]; then pass shaders-cli-downloads; else fail shaders-cli-downloads "$problems"; fi

echo "== the launcher"
log="$WORK/launcher.log"
VKPOST_GL_LIBRARY="$PRELOAD" VKPOST_CONFIG="$GRAY" timeout 120 sh "$LAUNCHER" "$APP" --frames 6 >"$log" 2>&1
problems="$(check_run launcher $? "$log")"
color_near "$(awk '/^pixel top/ { print $3 }' "$log")" "$GRAY_TOP" || problems+="no effects; "
if [ -z "$problems" ]; then pass launcher; else fail launcher "$problems"; fi

# a library that is preloaded after vkPost's and hooks functions of its own: it gets the ones behind it (tests/gl/next_test.c)
log="$WORK/next-function.log"
VKPOST_CONFIG="$GRAY" LD_PRELOAD="$PRELOAD:$BUILD_DIR/tests/libvkpost-gl-next-test.so" NEXT_TEST=1 timeout 120 "$APP" --frames 1 >"$log" 2>&1
if grep -q "^next test: ok" "$log"; then pass next-function; else fail next-function "$(grep -m1 "^next test:" "$log" || echo "nothing said")"; fi

# another library that is preloaded and has the functions that show a frame (MangoHud, Steam's overlay; tests/gl/overlay.c):
# before and after vkpost in the launch options, for programs that link OpenGL and that look it up, and the ways such a
# library gets to the real function. It sees every frame once, with the effects
OVERLAY="$BUILD_DIR/tests/libvkpost-gl-overlay.so"
for order in "overlay vkpost" "vkpost overlay"; do
    for api in glx egl; do
        for load in linked dlsym; do
            for calls in next opengl first; do
                name="overlay-${order%% *}-first-$api-$load-$calls"
                log="$WORK/$name.log"
                if [ "$order" = "overlay vkpost" ]; then
                    OVERLAY_CALLS="$calls" LD_PRELOAD="${SANITIZER_PRELOAD:+$SANITIZER_PRELOAD:}$OVERLAY" VKPOST_GL_LIBRARY="$PRELOAD" VKPOST_CONFIG="$GRAY" timeout 120 \
                        sh "$LAUNCHER" "$APP" --api "$api" --load "$load" --frames 6 >"$log" 2>&1
                else
                    # shellcheck disable=SC2016 # the launcher's LD_PRELOAD
                    OVERLAY_CALLS="$calls" OVERLAY="$OVERLAY" VKPOST_GL_LIBRARY="$PRELOAD" VKPOST_CONFIG="$GRAY" timeout 120 \
                        sh "$LAUNCHER" sh -c 'LD_PRELOAD="$LD_PRELOAD:$OVERLAY" exec "$@"' sh "$APP" --api "$api" --load "$load" --frames 6 >"$log" 2>&1
                fi
                problems="$(check_run "$name" $? "$log")"
                color_near "$(awk '/^pixel top/ { print $3 }' "$log")" "$GRAY_TOP" || problems+="no effects; "
                seen="$(sed -n 's/^overlay: 6 frames, 1 deep, the last one //p' "$log")"
                color_near "${seen:-none}" "$GRAY_BOTTOM" || problems+="the other library: $(grep '^overlay:' "$log" || echo "no frames"); "
                if [ -z "$problems" ]; then pass "$name"; else fail "$name" "$problems"; fi
            done
        done
    done
done

# the Vulkan side of the launcher: the layer, registered for the tests only (not with a sanitizer build: the layer
# would be loaded into programs without the sanitizer runtime)
VULKAN_LAYER=0
if [ -z "${SANITIZER_PRELOAD:-}" ] && [ -f "$BUILD_DIR/src/libvkpost.so" ] && [ -f "$BUILD_DIR/config/vkPost.json" ]; then
    mkdir -p "$WORK/data/vulkan/implicit_layer.d"
    sed "s|\"library_path\": \"[^\"]*\"|\"library_path\": \"$BUILD_DIR/src/libvkpost.so\"|" "$BUILD_DIR/config/vkPost.json" \
        >"$WORK/data/vulkan/implicit_layer.d/vkPost.json"
    VULKAN_LAYER=1
fi

# a Vulkan game started with the launcher gets the Vulkan layer (ENABLE_VKPOST=1)
if [ "$VULKAN_LAYER" = 1 ] && command -v vkcube >/dev/null; then
    log="$WORK/launcher-vulkan.log"
    XDG_DATA_HOME="$WORK/data" VKPOST_GL_LIBRARY="$PRELOAD" VKPOST_CONFIG="$GRAY" VKPOST_LOG_LEVEL=info \
        timeout 120 sh "$LAUNCHER" vkcube --c 20 >"$log" 2>&1
    code=$?
    problems=""
    [ "$code" -eq 0 ] || problems+="exit code $code; "
    grep -q '^vkPost info:  application: vkcube' "$log" || problems+="the Vulkan layer wasn't loaded; "
    grep -q 'vkPost err' "$log" && problems+="$(grep -m1 'vkPost err' "$log"); "
    if [ -z "$problems" ]; then pass launcher-vulkan; else fail launcher-vulkan "$problems"; fi
else
    echo "== skipping the launcher with a Vulkan program (needs vkcube and the Vulkan layer built)"
fi

# OpenGL on Vulkan with Mesa's Zink (only on a CPU driver like lavapipe when told to)
if [ "$VULKAN_LAYER" = 1 ] \
    && LIBGL_ALWAYS_SOFTWARE=1 MESA_LOADER_DRIVER_OVERRIDE=zink __GLX_VENDOR_LIBRARY_NAME=mesa glxinfo -B 2>/dev/null | grep -q 'renderer string: zink'; then
    # --zink: the Vulkan layer and no OpenGL library
    log="$WORK/zink.log"
    XDG_DATA_HOME="$WORK/data" LIBGL_ALWAYS_SOFTWARE=1 VKPOST_CONFIG="$GRAY" timeout 120 sh "$LAUNCHER" --zink "$APP" --frames 6 >"$log" 2>&1
    problems="$(check_run zink $? "$log")"
    grep -q "OpenGL 4" "$log" && problems+="vkPost's OpenGL library was loaded; "
    color_near "$(awk '/^pixel top/ { print $3 }' "$log")" "$GRAY_TOP" || problems+="no effects; "
    if [ -z "$problems" ]; then pass zink; else fail zink "$problems"; fi

    # an OpenGL game whose OpenGL runs on Zink anyway (the default on some drivers, NVK for example), started with the
    # launcher: both the OpenGL library and the Vulkan layer are there, the effects must be applied once. An inverting
    # LUT shows it: applied twice, the colors would be the original ones again.
    log="$WORK/launcher-zink.log"
    XDG_DATA_HOME="$WORK/data" LIBGL_ALWAYS_SOFTWARE=1 MESA_LOADER_DRIVER_OVERRIDE=zink __GLX_VENDOR_LIBRARY_NAME=mesa \
        VKPOST_GL_LIBRARY="$PRELOAD" VKPOST_CONFIG="effects=lut;lutFile=$LUT_CUBE" \
        timeout 120 sh "$LAUNCHER" "$APP" --frames 6 >"$log" 2>&1
    problems="$(check_run launcher-zink $? "$log")"
    grep -q "Vulkan layer applies the effects" "$log" || problems+="the OpenGL library didn't leave Zink to the Vulkan layer; "
    color_near "$(awk '/^pixel top/ { print $3 }' "$log")" "51,204,204" || problems+="top is $(awk '/^pixel top/ { print $3 }' "$log"), the LUT wasn't applied once; "
    color_near "$(awk '/^pixel bottom/ { print $3 }' "$log")" "204,204,51" || problems+="bottom is $(awk '/^pixel bottom/ { print $3 }' "$log"); "
    if [ -z "$problems" ]; then pass launcher-zink; else fail launcher-zink "$problems"; fi

    # the same with an OpenGL ES context (EGL): the Vulkan layer applies the effects, once
    log="$WORK/launcher-zink-es.log"
    XDG_DATA_HOME="$WORK/data" LIBGL_ALWAYS_SOFTWARE=1 MESA_LOADER_DRIVER_OVERRIDE=zink __GLX_VENDOR_LIBRARY_NAME=mesa \
        VKPOST_GL_LIBRARY="$PRELOAD" VKPOST_CONFIG="effects=lut;lutFile=$LUT_CUBE" \
        timeout 120 sh "$LAUNCHER" "$APP" --frames 6 --api egl --profile es >"$log" 2>&1
    problems="$(check_run launcher-zink-es $? "$log")"
    grep -q "Vulkan layer applies the effects" "$log" || problems+="the OpenGL library didn't leave Zink to the Vulkan layer; "
    color_near "$(awk '/^pixel top/ { print $3 }' "$log")" "51,204,204" || problems+="top is $(awk '/^pixel top/ { print $3 }' "$log"), the LUT wasn't applied once; "
    color_near "$(awk '/^pixel bottom/ { print $3 }' "$log")" "204,204,51" || problems+="bottom is $(awk '/^pixel bottom/ { print $3 }' "$log"); "
    if [ -z "$problems" ]; then pass launcher-zink-es; else fail launcher-zink-es "$problems"; fi

    # only the OpenGL library (LD_PRELOAD without the launcher): it applies the effects on Zink itself
    log="$WORK/opengl-on-zink.log"
    LIBGL_ALWAYS_SOFTWARE=1 MESA_LOADER_DRIVER_OVERRIDE=zink __GLX_VENDOR_LIBRARY_NAME=mesa LD_PRELOAD="$PRELOAD" \
        VKPOST_CONFIG="effects=lut;lutFile=$LUT_CUBE" timeout 120 "$APP" --frames 6 --debug >"$log" 2>&1
    problems="$(check_run opengl-on-zink $? "$log")"
    color_near "$(awk '/^pixel top/ { print $3 }' "$log")" "51,204,204" || problems+="top is $(awk '/^pixel top/ { print $3 }' "$log"); "
    if [ -z "$problems" ]; then pass opengl-on-zink; else fail opengl-on-zink "$problems"; fi
else
    echo "== skipping Zink (needs glxinfo, Mesa's Zink and the Vulkan layer built)"
fi

# waits until the SDL test program has drawn 10 frames (slow with the sanitizers), 0 if it has
wait_for_frames() {
    for _ in $(seq 1 600); do
        grep -q '10 frames drawn' "$1" && return 0
        kill -0 "$2" 2>/dev/null || return 1
        sleep 0.1
    done
    return 1
}

# SDL loads OpenGL with dlopen and dlsym, like most native games
if [ -f "$SDL_APP" ]; then
    echo "== SDL"
    log="$WORK/sdl-x11.log"
    rm -f "$WORK/stop"
    VKPOST_CONFIG="$GRAY" LD_PRELOAD="$PRELOAD" SDL_VIDEODRIVER=x11 timeout 120 "$SDL_APP" --frames 100000 --wait-ms 30 \
        --stop-file "$WORK/stop" >"$log" 2>&1 &
    SDL_PID=$!
    problems=""
    if wait_for_frames "$log" "$SDL_PID"; then
        shot vkpost-gl-sdl-test "$WORK/sdl-x11.png"
    else
        problems+="no frames drawn; "
    fi
    touch "$WORK/stop"
    wait "$SDL_PID"
    code=$?
    [ "$code" -eq 0 ] || problems+="exit code $code; "
    grep -q 'frames done' "$log" || problems+="didn't quit cleanly; "
    grep -q 'vkPost err' "$log" && problems+="$(grep -m1 'vkPost err' "$log"); "
    color_near "$(png_pixel "$WORK/sdl-x11.png" 160 60)" "$GRAY_TOP" || problems+="top is $(png_pixel "$WORK/sdl-x11.png" 160 60); "
    if [ -z "$problems" ]; then pass sdl-x11; else fail sdl-x11 "$problems"; fi

    # exit() in one thread while another one draws: vkPost finishes first (src/program_end.cpp). From the first frame on, whose
    # shaders the driver compiles, and later with the C library's own exit(), as when a program returns from main()
    for way in exit exit-later; do
        bad=0
        for n in $(seq 15); do
            MESA_SHADER_CACHE_DISABLE=1 VKPOST_CONFIG="effects=cas:smaa:taa:deband:grain" LD_PRELOAD="$PRELOAD" SDL_VIDEODRIVER=x11 timeout 60 "$SDL_APP" --frames 100000 \
                --wait-ms 1 "--$way" $((n * 20)) >"$WORK/sdl-$way-$n.log" 2>&1 || bad=$((bad + 1))
        done
        if [ "$bad" -eq 0 ] && grep -q '^exit$' "$WORK/sdl-$way-1.log"; then pass "sdl-$way"; else fail "sdl-$way" "$bad of 15 crashed (sdl-$way-*.log)"; fi
    done

    if command -v sway >/dev/null && command -v grim >/dev/null; then
        WL_RUNTIME="$WORK/wayland"
        mkdir -p "$WL_RUNTIME"
        chmod 700 "$WL_RUNTIME"
        printf 'output HEADLESS-1 resolution 640x480\ndefault_border none\nxwayland disable\n' >"$WORK/sway.conf"
        env -u DISPLAY XDG_RUNTIME_DIR="$WL_RUNTIME" WLR_BACKENDS=headless WLR_LIBINPUT_NO_DEVICES=1 WLR_RENDERER=pixman \
            sway -c "$WORK/sway.conf" >"$WORK/sway.log" 2>&1 &
        SWAY_PID=$!
        sleep 3
        WL_SOCKET="$(cd "$WL_RUNTIME" && ls wayland-* 2>/dev/null | grep -v lock | head -n1)"
        log="$WORK/sdl-wayland.log"
        problems=""
        rm -f "$WORK/stop"
        if [ -z "$WL_SOCKET" ]; then
            problems+="sway did not start; "
        else
            env -u DISPLAY XDG_RUNTIME_DIR="$WL_RUNTIME" WAYLAND_DISPLAY="$WL_SOCKET" SDL_VIDEODRIVER=wayland VKPOST_CONFIG="$GRAY" \
                LD_PRELOAD="$PRELOAD" timeout 120 "$SDL_APP" --frames 100000 --wait-ms 30 --stop-file "$WORK/stop" >"$log" 2>&1 &
            SDL_PID=$!
            if wait_for_frames "$log" "$SDL_PID"; then
                sleep 0.5 # until sway has shown the newest frame
                XDG_RUNTIME_DIR="$WL_RUNTIME" WAYLAND_DISPLAY="$WL_SOCKET" grim "$WORK/sdl-wayland.png"
            else
                problems+="no frames drawn; "
            fi
            touch "$WORK/stop"
            wait "$SDL_PID"
            code=$?
            [ "$code" -eq 0 ] || problems+="exit code $code; "
            grep -q 'frames done' "$log" || problems+="didn't quit cleanly; "
            grep -q 'video driver: wayland' "$log" || problems+="not on Wayland; "
            grep -q 'vkPost err' "$log" && problems+="$(grep -m1 'vkPost err' "$log"); "
            # inside the window's top and bottom halves, whether sway tiles it (it fills the 640x480 output) or floats it
            # (320x240 in the middle)
            color_near "$(png_pixel "$WORK/sdl-wayland.png" 320 180)" "$GRAY_TOP" || problems+="top is $(png_pixel "$WORK/sdl-wayland.png" 320 180); "
            color_near "$(png_pixel "$WORK/sdl-wayland.png" 320 300)" "$GRAY_BOTTOM" || problems+="bottom is $(png_pixel "$WORK/sdl-wayland.png" 320 300); "
            if [ -n "$problems" ]; then
                # for comparison: the same program without vkPost
                rm -f "$WORK/stop"
                env -u DISPLAY XDG_RUNTIME_DIR="$WL_RUNTIME" WAYLAND_DISPLAY="$WL_SOCKET" SDL_VIDEODRIVER=wayland \
                    timeout 120 "$SDL_APP" --frames 100000 --wait-ms 30 --stop-file "$WORK/stop" >"$WORK/sdl-wayland-without-vkpost.log" 2>&1 &
                SDL_PID=$!
                if wait_for_frames "$WORK/sdl-wayland-without-vkpost.log" "$SDL_PID"; then
                    sleep 0.5
                    XDG_RUNTIME_DIR="$WL_RUNTIME" WAYLAND_DISPLAY="$WL_SOCKET" grim "$WORK/sdl-wayland-without-vkpost.png"
                    problems+="without vkPost top is $(png_pixel "$WORK/sdl-wayland-without-vkpost.png" 320 180), bottom $(png_pixel "$WORK/sdl-wayland-without-vkpost.png" 320 300); "
                fi
                touch "$WORK/stop"
                wait "$SDL_PID" 2>/dev/null
                XDG_RUNTIME_DIR="$WL_RUNTIME" WAYLAND_DISPLAY="$WL_SOCKET" swaymsg -t get_tree >"$WORK/sway-tree.json" 2>&1
            fi
        fi
        if [ -z "$problems" ]; then pass sdl-wayland; else fail sdl-wayland "$problems"; fi

        # SDL ends and starts again, and gets OpenGL at another place in memory (tests/gl/reload_test.c)
        log="$WORK/sdl-reload.log"
        problems=""
        env -u DISPLAY XDG_RUNTIME_DIR="$WL_RUNTIME" WAYLAND_DISPLAY="$WL_SOCKET" SDL_VIDEODRIVER=wayland VKPOST_CONFIG="$GRAY" \
            LD_PRELOAD="$PRELOAD" timeout 120 "$BUILD_DIR/tests/vkpost-gl-reload-test" >"$log" 2>&1 || problems+="exit code $?; "
        grep -q '^round 4' "$log" || problems+="it didn't start four times; "
        grep -q 'vkPost err' "$log" && problems+="$(grep -m1 'vkPost err' "$log"); "
        kill "$SWAY_PID" 2>/dev/null
        wait "$SWAY_PID" 2>/dev/null
        if [ -z "$problems" ]; then pass sdl-reload; else fail sdl-reload "$problems"; fi
    else
        echo "== skipping SDL on Wayland (needs sway and grim)"
    fi
else
    echo "== skipping SDL (vkpost-gl-sdl-test not built, needs SDL2)"
fi

if [ -n "${RESHADE_SHADERS:-}" ]; then
    IFS=':' read -r -a collections <<<"$RESHADE_SHADERS"
    search_paths=""
    for collection in "${collections[@]}"; do
        search_paths+="${search_paths:+:}$collection/**"
    done
    # each shader in desktop OpenGL and in OpenGL ES; tests/reshade-expected-skips-es.txt lists the ones that need
    # what GLSL ES doesn't have (reading and writing an RGBA8 storage in one pass)
    for api in gl es; do
        app_options=()
        skips=("$SRC_DIR/tests/reshade-expected-skips.txt")
        if [ "$api" = es ]; then
            app_options=(--api egl --profile es)
            skips+=("$SRC_DIR/tests/reshade-expected-skips-es.txt")
        fi
        for collection in "${collections[@]}"; do
            echo "== ReShade shaders from $collection ($api)"
            while IFS= read -r fx; do
                name="reshade-$api-$(basename "$collection")-$(basename "$fx" .fx)"
                if grep -qx "$(basename "$fx")" "$SRC_DIR/tests/reshade-excluded.txt" 2>/dev/null; then
                    echo "SKIP  $name (excluded, see tests/reshade-excluded.txt)"
                    continue
                fi
                log="$WORK/$name.log"
                VKPOST_CONFIG="effects=shader;shader=$fx;reshadeTexturePath=$search_paths;reshadeIncludePath=$search_paths" \
                    LD_PRELOAD="$PRELOAD" timeout 120 "$APP" --frames 3 --debug "${app_options[@]}" >"$log" 2>&1
                code=$?
                expected=""
                if cat "${skips[@]}" 2>/dev/null | grep -qx "$(basename "$fx")"; then
                    # shaders that are invalid or use features vkPost doesn't support yet must be skipped cleanly
                    expected="could not be loaded"
                fi
                problems="$(check_run "$name" $code "$log" "$expected")"
                if [ -z "$problems" ]; then pass "$name"; else fail "$name" "$problems"; fi
            done < <(find "$collection" -name '*.fx' | sort)
        done
    done
fi

echo
echo "$PASSED passed, $FAILED failed"
if [ "$FAILED" -gt 0 ]; then
    for name in "${FAILED_NAMES[@]}"; do
        echo "---- $name"
        tail -n 20 "$WORK/$name.log" 2>/dev/null
    done
    exit 1
fi
