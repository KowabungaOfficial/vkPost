#!/usr/bin/env bash
# Runtime tests for vkPost: runs vkcube with the layer on a software (lavapipe) or real GPU under the Khronos
# validation layer with synchronization validation, and fails on crashes, validation errors and wrong output.
#
# usage: tests/run-runtime-tests.sh [build-dir]
#
# needs: vkcube (vulkan-tools), the Khronos validation layer, Xvfb (if DISPLAY is not set),
#        xdotool, x11-utils and ImageMagick for the interactive and image checks.
# optional: RESHADE_SHADERS=/path/to/reshade-shaders[:/path/to/more-shaders] runs every .fx file as an effect.

set -u
# a crash in vkPost ends the program here, instead of being caught (tests/run-crash-tests.sh tests that)
export VKPOST_CRASH_GUARD=0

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
            Xvfb ":$n" -noreset -screen 0 1024x768x24 >/dev/null 2>&1 &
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
TECH_FX="$WORK/Tech.fx"
printf '%s\n' 'void VS(uint id : SV_VertexID, out float4 position : SV_Position) { position = float4(id == 2 ? 3.0 : -1.0, id == 1 ? 3.0 : -1.0, 0.0, 1.0); }' \
    'float4 PS(float4 p : SV_Position) : SV_Target { return 1.0; }' 'technique Only { pass { VertexShader = VS; PixelShader = PS; } }' >"$TECH_FX"

echo "== a program without windows"
# (vkPost adds an extension to the instance for Auto HDR, which only goes with windows)
if cc -o "$WORK/vulkan-instance-test" "$SRC_DIR/tests/vulkan-instance-test.c" -ldl 2>/dev/null; then
    # (a layer built with sanitizers needs their runtimes to be there first)
    SANITIZERS="$(ldd "$BUILD_DIR/src/libvkpost.so" | awk '/lib(a|ub|t)san/ { print $3 }' | tr '\n' ':')"
    VKPOST_LOG_LEVEL=info VKPOST_CONFIG="effects=cas" timeout 60 env LD_PRELOAD="$SANITIZERS" "$WORK/vulkan-instance-test" >"$WORK/no-windows.log" 2>&1
    code=$?
    grep -q 'vkPost info:  application: vulkan-instance-test' "$WORK/no-windows.log" || code=99
    check_log no-windows "$code" "$WORK/no-windows.log"
else
    echo "SKIP  no-windows (no C compiler)"
fi

echo "== effects"
run_cube cas "effects=cas"
run_cube cas-negative "effects=cas;casSharpness=-0.5"
run_cube dls "effects=dls"
run_cube fxaa "effects=fxaa"
run_cube smaa-luma "effects=smaa;smaaEdgeDetection=luma"
run_cube smaa-color "effects=smaa;smaaEdgeDetection=1"
# vkcube's depth buffer is chosen though its render pass discards it (VK_ATTACHMENT_STORE_OP_DONT_CARE)
VKPOST_LOG_LEVEL=info run_cube smaa-depth "effects=smaa;smaaEdgeDetection=depth;depthCapture=on" "depth buffer: [0-9]*x[0-9]* D16_UNORM"

# frames vkPost presents between vkcube's (in images it acquires itself), with the validation layers
VKPOST_LOG_LEVEL=info run_cube extra-bfi "effects=cas;bfi=on" "black frame insertion (2x"
VKPOST_LOG_LEVEL=info run_cube extra-crt "effects=cas;crtBeam=on;crtBeamFrames=3" "the CRT beam simulator (3x"
VKPOST_LOG_LEVEL=info run_cube extra-framegen "effects=cas;frameGeneration=on" "frame generation (2x"
VKPOST_LOG_LEVEL=info run_cube extra-framegen4 "effects=cas;frameGeneration=4" "frame generation (4x"
# adaptive: vkcube makes far more frames than a 24 Hz screen shows, so none are generated
VKPOST_LOG_LEVEL=info run_cube extra-framegen-adaptive "effects=cas;frameGeneration=adaptive;refreshRate=24" "adaptive frame generation: 1x"

# upscaling: vkcube takes the smaller window size vkPost tells it (X11), the screenshot has the window's size
for mode in fsr nis temporal sharp integer bilinear; do
    VKPOST_LOG_LEVEL=info run_cube "upscale-$mode" "effects=cas;upscale=$mode;renderScale=0.5;screenshotAtFrame=10;screenshotDir=$WORK/upscale-$mode" \
        "upscale: the game renders at"
    size="$(python3 -c 'import sys,os; from PIL import Image; d=sys.argv[1]; f=sorted(os.listdir(d)); print("%dx%d" % Image.open(os.path.join(d, f[-1])).size if f else "none")' "$WORK/upscale-$mode" 2>/dev/null)"
    window="$(grep -m1 -o 'upscaled to [0-9]*x[0-9]*' "$WORK/upscale-$mode.log" | cut -d' ' -f3)"
    if [ -n "$window" ] && [ "$size" = "$window" ]; then
        echo "PASS  upscale-$mode-screenshot"
        PASSED=$((PASSED + 1))
    else
        echo "FAIL  upscale-$mode-screenshot: $size, the window is ${window:-unknown}"
        FAILED=$((FAILED + 1))
        FAILED_NAMES+=("upscale-$mode-screenshot")
    fi
done

# supersampling: vkcube takes the larger size, its depth buffer has it too (vkcube's window is 500x500)
VKPOST_LOG_LEVEL=info run_cube supersampling "effects=cas;supersampling=2" "supersampling: the game renders at 1000x1000, scaled down to 500x500"
VKPOST_LOG_LEVEL=info run_cube supersampling-depth "effects=smaa;smaaEdgeDetection=depth;depthCapture=on;supersampling=1.5" "depth buffer: 750x750 D16_UNORM"

echo "== screen profiles"
# shot_corner <folder>: the gray of the top left corner of the latest screenshot (vkcube's background, 51 without one)
shot_corner() {
    python3 -c 'import sys,os; from PIL import Image; d=sys.argv[1]; f=sorted(os.listdir(d)); print(Image.open(os.path.join(d, f[-1])).convert("L").getpixel((2, 2)) if f else -1)' "$1" 2>/dev/null
}
# check_corner <name> <minimum> <maximum>
check_corner() {
    local gray
    gray="$(shot_corner "$WORK/$1-shots")"
    if [ -n "$gray" ] && [ "$gray" -ge "$2" ] && [ "$gray" -le "$3" ]; then
        echo "PASS  $1-colors"
        PASSED=$((PASSED + 1))
    else
        echo "FAIL  $1-colors: the background is ${gray:-unknown}, not $2 to $3"
        FAILED=$((FAILED + 1))
        FAILED_NAMES+=("$1-colors")
    fi
}
# a 3D LUT that inverts: the dark background comes out light
INVERT_CUBE="$WORK/invert.cube"
{
    printf 'LUT_3D_SIZE 2\n'
    for b in 0 1; do for g in 0 1; do for r in 0 1; do printf '%d %d %d\n' $((1 - r)) $((1 - g)) $((1 - b)); done; done; done
} >"$INVERT_CUBE"
VKPOST_LOG_LEVEL=info run_cube screenprofile-cube "effects=cas;screenProfile=$INVERT_CUBE;screenshotAtFrame=10;screenshotDir=$WORK/screenprofile-cube-shots" \
    "screen profile $INVERT_CUBE"
check_corner screenprofile-cube 190 220
# an ICC profile of sRGB's primaries and curve whose calibration curves (vcgt) halve everything
python3 - "$WORK/half.icc" <<'PYEOF'
import struct, sys
def fixed(v): return struct.pack('>i', round(v * 65536))
def tag(kind, body):
    t = kind + b'\0\0\0\0' + body
    return t + b'\0' * (-len(t) % 4)
srgb = [[0.4360747, 0.3850649, 0.1430804], [0.2225045, 0.7168786, 0.0606169], [0.0139322, 0.0971045, 0.7141733]]
tags = []
for c, name in enumerate([b'rXYZ', b'gXYZ', b'bXYZ']):
    tags.append((name, tag(b'XYZ ', b''.join(fixed(srgb[r][c]) for r in range(3)))))
curve = tag(b'para', struct.pack('>HH', 3, 0) + b''.join(fixed(p) for p in (2.4, 1 / 1.055, 0.055 / 1.055, 1 / 12.92, 0.04045)))
tags += [(b'rTRC', curve), (b'gTRC', curve), (b'bTRC', curve)]
tags.append((b'vcgt', tag(b'vcgt', struct.pack('>I', 1) + (fixed(1.0) + fixed(0.0) + fixed(0.5)) * 3)))
offset = 128 + 4 + 12 * len(tags)
table, data = struct.pack('>I', len(tags)), b''
for name, body in tags:
    table += name + struct.pack('>II', offset + len(data), len(body))
    data += body
header = bytearray(128)
header[8] = 2
header[12:16], header[16:20], header[20:24], header[36:40] = b'mntr', b'RGB ', b'XYZ ', b'acsp'
profile = bytes(header) + table + data
open(sys.argv[1], 'wb').write(struct.pack('>I', len(profile)) + profile[4:])
PYEOF
VKPOST_LOG_LEVEL=info run_cube screenprofile-icc "effects=cas;screenProfile=$WORK/half.icc;screenshotAtFrame=10;screenshotDir=$WORK/screenprofile-icc-shots" \
    "screen profile $WORK/half.icc"
check_corner screenprofile-icc 20 32
# without the calibration curves the profile changes nothing; a monitor's own profile wins (Xvfb's is "screen")
run_cube screenprofile-no-curves "effects=cas;screenProfile=$WORK/half.icc;screenProfileCurves=off;screenshotAtFrame=10;screenshotDir=$WORK/screenprofile-no-curves-shots"
check_corner screenprofile-no-curves 45 58
VKPOST_LOG_LEVEL=info run_cube screenprofile-monitor "effects=cas;screenProfile=$WORK/half.icc;screenProfile.screen=$INVERT_CUBE;screenshotAtFrame=10;screenshotDir=$WORK/screenprofile-monitor-shots" \
    "screen profile $INVERT_CUBE for screen"
check_corner screenprofile-monitor 190 220
# what can't be read is said, the game runs on
printf 'not a profile' >"$WORK/broken.icc"
run_cube screenprofile-broken "effects=cas;screenProfile=$WORK/broken.icc" "not an ICC profile"

echo "== the presets that come with vkPost"
for preset in "$SRC_DIR"/presets/*.conf; do
    name="preset-$(basename "$preset" .conf)"
    cp "$preset" "$WORK/$name.conf"
    case "$name" in
        # (an SDR window: Auto HDR says why it can't)
        preset-autohdr) expected="autohdr: the window can't show HDR" ;;
        preset-retro-crt)
            # CRT-Royale, when its collection and reshade-shaders (ReShade.fxh) are there, found like installed ones
            crt="$(printf '%s' "${RESHADE_SHADERS:-}" | tr ':' '\n' | grep -m1 crt-royale)"
            base="$(printf '%s' "${RESHADE_SHADERS:-}" | tr ':' '\n' | grep -m1 '/reshade-shaders$')"
            if [ -z "$crt" ] || [ -z "$base" ]; then
                echo "SKIP  $name (no crt-royale and reshade-shaders in RESHADE_SHADERS)"
                continue
            fi
            printf 'reshadeIncludePath = "%s/**:%s/**"\nreshadeTexturePath = "%s/**:%s/**"\n' "$crt" "$base" "$crt" "$base" >>"$WORK/$name.conf"
            expected=""
            ;;
        *) expected="" ;;
    esac
    log="$WORK/$name.log"
    VKPOST_CONFIG_FILE="$WORK/$name.conf" timeout 120 vkcube --c 30 >"$log" 2>&1
    check_log "$name" $? "$log" "$expected"
done
if [ -f "$BUILD_DIR/src/vkpost" ]; then
    # imported into a config, exported again, imported under another name
    home="$WORK/presets-home"
    mkdir -p "$home/data/vkPost/presets"
    cp "$SRC_DIR"/presets/*.conf "$home/data/vkPost/presets/"
    problems=""
    run_presets() { HOME="$home" XDG_CONFIG_HOME="$home/config" XDG_DATA_HOME="$home/data" VKPOST_CONFIG_FILE= sh "$BUILD_DIR/src/vkpost" presets "$@" 2>&1; }
    run_presets list | grep -q "sharpen .*CAS" || problems+="list: $(run_presets list | tr '\n' ' '); "
    run_presets import sharpen | grep -q "added the preset \[sharpen\]" || problems+="import sharpen failed; "
    run_presets import retro-crt | grep -q "vkpost shaders install crt-royale" || problems+="import retro-crt doesn't say what it needs; "
    config="$home/config/vkPost/vkPost.conf"
    grep -q '^\[sharpen\]' "$config" && grep -q '^casSharpness = 0.6' "$config" || problems+="the config: $(tr '\n' ' ' <"$config"); "
    run_presets export sharpen "$WORK/shared.conf" >/dev/null
    grep -q '^# vkPost preset: sharpen' "$WORK/shared.conf" && grep -q '^effects = cas' "$WORK/shared.conf" ||
        problems+="the export: $(tr '\n' ' ' <"$WORK/shared.conf"); "
    run_presets import "$WORK/shared.conf" --as again | grep -q "added the preset \[again\]" || problems+="import --as failed; "
    run_presets import sharpen | grep -q "replaced the preset \[sharpen\]" || problems+="a second import doesn't replace it; "
    [ "$(grep -c '^\[sharpen\]' "$config")" = 1 ] || problems+="[sharpen] is in the config $(grep -c '^\[sharpen\]' "$config") times; "
    # the game switches to it
    log="$WORK/preset-switch.log"
    VKPOST_LOG_LEVEL=debug VKPOST_CONFIG_FILE="$config" VKPOST_CONFIG="preset=again" timeout 120 vkcube --c 20 >"$log" 2>&1
    grep -q "vkPost err" "$log" && problems+="with the preset: $(grep -m1 'vkPost err' "$log"); "
    grep -q "created effect cas" "$log" || problems+="the preset's cas isn't made; "
    if [ -n "$problems" ]; then
        echo "FAIL  presets-command: $problems"
        FAILED=$((FAILED + 1))
        FAILED_NAMES+=("presets-command")
    else
        echo "PASS  presets-command"
        PASSED=$((PASSED + 1))
    fi

    # the launcher's own options, and what it says to a mistyped one instead of running it as a game
    problems=""
    version="$(sed -n "s/^ *version: '\([^']*\)'.*/\1/p" "$SRC_DIR/meson.build" | head -n1)"
    mkdir -p "$WORK/gui/bin" "$WORK/gui/share/vkPost/settings"
    install -m 755 "$BUILD_DIR/src/vkpost" "$BUILD_DIR/app/vkpost-settings" "$WORK/gui/bin/"
    cp "$BUILD_DIR/app/app.py" "$SRC_DIR/app/core.py" "$SRC_DIR/app/options.json" "$WORK/gui/share/vkPost/settings/"
    for shell in sh dash bash; do
        command -v "$shell" >/dev/null || continue
        # said <exit status> <text> <arguments...>: the launcher ends with the status and says the text
        said() {
            local status="$1" text="$2" out got=0
            shift 2
            out="$("$shell" "$BUILD_DIR/src/vkpost" "$@" 2>&1)" || got=$?
            [ "$got" = "$status" ] && grep -qF -- "$text" <<<"$out" || problems+="$shell vkpost $*: status $got, $(head -n1 <<<"$out"); "
        }
        said 0 "vkpost $version" --version
        said 0 "vkpost $version" -V
        said 0 "usage: vkpost" --help
        said 1 "usage: vkpost"
        said 1 "vkpost: unknown option --versoin" --versoin
        said 1 "vkpost: unknown option --fps" --zink --fps
        said 127 "vkpost: sttaus is no command of vkpost" sttaus
        said 127 "vkpost: no-such-game is no command of vkpost" --zink no-such-game
        # a game still gets its own options, its status is the launcher's, and a path is run as it is
        said 0 "game got --version and --help" sh -c 'echo "game got $1 and $2"' game --version --help
        said 0 "game after --" -- sh -c 'echo "game after --"'
        said 3 "" sh -c "exit 3"
        said 0 "ENABLE_VKPOST=1" /usr/bin/env
        [ "$("$shell" "$BUILD_DIR/src/vkpost" --version 2>/dev/null)" = "vkpost $version" ] || problems+="$shell: --version isn't alone on stdout; "
        # the settings app, installed next to it
        [ "$("$shell" "$WORK/gui/bin/vkpost" gui --version 2>&1)" = "vkPost settings $version" ] || problems+="$shell: vkpost gui doesn't start the settings app; "
    done
    if [ -n "$problems" ]; then
        echo "FAIL  launcher-options: $problems"
        FAILED=$((FAILED + 1))
        FAILED_NAMES+=("launcher-options")
    else
        echo "PASS  launcher-options"
        PASSED=$((PASSED + 1))
    fi
fi
run_cube deband "effects=deband"
run_cube color "effects=color;colorSaturation=0.5;colorVibrance=0.3;colorGamma=1.2;colorTemperature=0.4"
run_cube lut-cube "effects=lut;lutFile=$LUT_CUBE"
run_cube rcas "effects=rcas;rcasSharpness=1;rcasDenoise=true"
run_cube grain "effects=grain;grainIntensity=0.6;grainColored=true"
run_cube vignette "effects=vignette;vignetteStrength=0.8"
run_cube chain "effects=smaa:cas:color:fxaa:dls:deband"
run_cube chain-new "effects=rcas:grain:vignette:color"
VKPOST_LOG_LEVEL=info run_cube gpu-times "effects=cas:fxaa;showTimings=on" "GPU time"
run_cube no-effects "effects=none"
run_cube reshade-missing-technique "effects=fx;fx=Nope@$TECH_FX" "technique Nope not found"
run_cube reshade-preset-missing "effects=p;p=$WORK/none.ini" "can't read the ReShade preset"
run_cube toggled-off "effects=cas;enableOnLaunch=false"
run_cube nis "effects=nis;nisSharpness=0.8"
# an SDR game: passed on, with a note
VKPOST_LOG_LEVEL=info run_cube hdrtonemap-sdr "effects=hdrtonemap:cas;hdrPeakBrightness=600;hdrBlackLevel=0.2" "hdrtonemap: the game isn't HDR"
run_cube low-latency-1 "effects=cas;maxFrameLatency=1"
run_cube low-latency-2 "effects=taa;maxFrameLatency=2;fpsLimit=200"
run_cube low-latency-no-effects "effects=none;maxFrameLatency=1"
run_cube colorblind-correct "effects=colorblind;colorblindType=protanopia"
run_cube colorblind-simulate "effects=colorblind;colorblindType=tritan;colorblindMode=simulate;colorblindStrength=0.6"
run_cube deband-options "effects=deband;debandThreshold=4;debandWeber=0.1;debandRange=24;debandIterations=4"
run_cube taa "effects=taa"
run_cube taa-still "effects=taa;taaMotionEstimation=off;taaSharpen=0"
run_cube cmaa2 "effects=cmaa2"
run_cube hud "effects=cas:grain:hud:colorblind;hudAreas=0,0,20,20:80,80,20,20;hudExceptAreas=0,0,5,5;hudShow=on"
run_cube hud-first "effects=hud:cas" "hud is the first effect"
run_cube hud-framegen "effects=cas:hud;frameGeneration=3"
run_cube cmaa2-ultra "effects=cmaa2;cmaa2Quality=ultra;cmaa2ExtraSharpness=on"
run_cube new-chain "effects=cmaa2:taa:nis:colorblind:deband:lut;lutFile=$LUT_CUBE;lutStrength=0.5;colorTint=0.3"
# a window that can't show HDR: autohdr says so and the rest works
VKPOST_LOG_LEVEL=info run_cube autohdr-sdr-window "effects=cas:autohdr" "autohdr: the window can't show HDR"

echo "== fpsLimit: 40 frames at 20 fps take 2 seconds, in both methods"
for method in late early; do
    log="$WORK/fps-$method.log"
    start=$(date +%s%N)
    VKPOST_CONFIG="effects=cas;fpsLimit=20;fpsLimitMethod=$method" timeout 120 vkcube --c 41 >"$log" 2>&1
    code=$?
    ms=$(( ($(date +%s%N) - start) / 1000000 ))
    if [ "$ms" -lt 1900 ]; then
        echo "FAIL  fps-limit-$method: 40 frames at 20 fps took only $ms ms"
        FAILED=$((FAILED + 1))
        FAILED_NAMES+=("fps-limit-$method")
    else
        check_log "fps-limit-$method" "$code" "$log"
    fi
done

echo "== pipeline cache: none for a program without effects; with effects, saved if the driver keeps data, and read by the next"
export XDG_CACHE_HOME="$WORK/pipeline-cache"
problems=""
if command -v vulkaninfo >/dev/null; then
    vulkaninfo --summary >"$WORK/pipeline-cache-vulkaninfo.log" 2>&1
    if ls "$XDG_CACHE_HOME"/vkPost/vulkan/pipelines-*.bin >/dev/null 2>&1; then
        problems+="vulkaninfo left a pipeline cache file; "
    fi
fi
VKPOST_CONFIG="effects=cas" timeout 120 vkcube --c 20 >"$WORK/pipeline-cache-1.log" 2>&1
# lavapipe keeps nothing in a pipeline cache but its header (it has a disk cache of its own): then there's no file
cache_file="$(ls "$XDG_CACHE_HOME"/vkPost/vulkan/pipelines-*.bin 2>/dev/null | head -n1)"
if [ -n "$cache_file" ] && [ "$(stat -c %s "$cache_file")" -le 32 ]; then
    problems+="a pipeline cache file with only the header; "
fi
VKPOST_LOG_LEVEL=debug VKPOST_CONFIG="effects=cas" timeout 120 vkcube --c 20 >"$WORK/pipeline-cache-2.log" 2>&1
if [ -n "$cache_file" ]; then
    grep -q "pipeline cache .*: [0-9]* bytes" "$WORK/pipeline-cache-2.log" || problems+="the second run didn't read the cache; "
else
    grep -q "pipeline cache .*: new" "$WORK/pipeline-cache-2.log" || problems+="no pipeline cache was made; "
fi
unset XDG_CACHE_HOME
if [ -n "$problems" ]; then
    echo "FAIL  pipeline-cache: $problems"
    FAILED=$((FAILED + 1))
    FAILED_NAMES+=("pipeline-cache")
else
    check_log pipeline-cache 0 "$WORK/pipeline-cache-2.log"
fi

echo "== copy path without VK_KHR_swapchain_mutable_format"
VKPOST_DISABLE_MUTABLE_FORMAT=1 run_cube no-mutable-chain "effects=smaa:cas:color"
VKPOST_DISABLE_MUTABLE_FORMAT=1 run_cube no-mutable-none "effects=none"

echo "== broken effects are skipped instead of crashing the game"
run_cube unknown-effect "effects=cas:doesnotexist:fxaa" 'effect "doesnotexist" could not be loaded'
run_cube missing-lut "effects=lut" 'effect "lut" could not be loaded'
run_cube bad-lut "effects=lut;lutFile=$BROKEN_FX" 'effect "lut" could not be loaded'
run_cube broken-shader "effects=cas:broken;broken=$BROKEN_FX" 'effect "broken" could not be loaded'
# a built-in name set to a shader is the shader (SweetFX's Vignette.fx in configs from before the built-in vignette)
run_cube reshade-named-like-builtin "effects=Vignette;Vignette=$BROKEN_FX" 'effect "Vignette" could not be loaded'
run_cube missing-shader "effects=missing;missing=/does/not/exist.fx" 'effect "missing" could not be loaded'
# shaders that crashed (null pointer write) and hung (endless loop, unbounded memory) ReShade's compiler, see src/reshade/VERSION
GLOBAL_FX="$WORK/GlobalInitializer.fx"
printf 'float c, c = -c;\nfloat4 PS(float4 p : SV_Position) : SV_Target { return c; }\ntechnique T { pass { PixelShader = PS; } }\n' >"$GLOBAL_FX"
run_cube global-initializer "effects=cas:bad;bad=$GLOBAL_FX" 'effect "bad" could not be loaded'
MACRO_FX="$WORK/MacroString.fx"
printf '#define f(s) s\nf(()"\n)\nfloat4 PS(float4 p : SV_Position) : SV_Target { return 1; }\ntechnique T { pass { PixelShader = PS; } }\n' >"$MACRO_FX"
run_cube unterminated-string-in-macro "effects=cas:bad;bad=$MACRO_FX" 'effect "bad" could not be loaded'
NESTED_MACRO_FX="$WORK/NestedMacroString.fx"
printf '#define f(a) a\nf(f("\n))\nfloat4 PS(float4 p : SV_Position) : SV_Target { return 1; }\ntechnique T { pass { PixelShader = PS; } }\n' >"$NESTED_MACRO_FX"
run_cube unterminated-string-in-nested-macro "effects=cas:bad;bad=$NESTED_MACRO_FX" 'effect "bad" could not be loaded'
# a NUL character at the end of a macro body made the preprocessor read past the end of it (seen with AddressSanitizer)
printf '#define A aaaaaaaaaaaaaaaaaaaaaaaaaaaa "x\000\nA\nfloat4 PS(float4 p : SV_Position) : SV_Target { return 1; }\ntechnique T { pass { PixelShader = PS; } }\n' >"$WORK/MacroNul.fx"
run_cube nul-in-macro "effects=cas:bad;bad=$WORK/MacroNul.fx" 'effect "bad" could not be loaded'
# the 33rd macro parameter (index 32, a space character in ReShade's encoding) was replaced by the first argument
PARAMS="$(seq -s, -f 'p%g' 0 33)"
ARGS="$(seq -s, 0 33)"
printf '#define F(%s) (p32 * 100 + p33)\n#define G(%s) p32 ## p33\n#if F(%s) != 3233 || G(%s) != 3233\n#error wrong\n#endif\n' \
    "$PARAMS" "$PARAMS" "$ARGS" "$ARGS" >"$WORK/Macro34.fx"
cat >>"$WORK/Macro34.fx" <<'FX'
void VS(uint id : SV_VertexID, out float4 position : SV_Position)
{
    float2 texcoord = float2((id == 2) ? 2.0 : 0.0, (id == 1) ? 2.0 : 0.0);
    position = float4(texcoord * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}
float4 PS(float4 position : SV_Position) : SV_Target { return 1; }
technique T { pass { VertexShader = VS; PixelShader = PS; } }
FX
run_cube macro-34-parameters "effects=m;m=$WORK/Macro34.fx"
# includes of things that aren't files: a named pipe blocked the game forever, and a directory (#include "" names the
# shader's own) made the compiler try to allocate 8 EiB on ext4
mkfifo "$WORK/pipe.fxh"
printf '#include "pipe.fxh"\nfloat4 PS(float4 p : SV_Position) : SV_Target { return 1; }\ntechnique T { pass { PixelShader = PS; } }\n' >"$WORK/IncludePipe.fx"
run_cube include-pipe "effects=cas:bad;bad=$WORK/IncludePipe.fx" 'could not open included file'
printf '#include ""\nfloat4 PS(float4 p : SV_Position) : SV_Target { return 1; }\ntechnique T { pass { PixelShader = PS; } }\n' >"$WORK/IncludeDirectory.fx"
run_cube include-directory "effects=cas:bad;bad=$WORK/IncludeDirectory.fx" 'could not open included file'

echo "== sharpening: cas and dls against a model of the shader, and what their options promise"
SHARP="$WORK/sharpening"
NOISE_FX="$WORK/Noise.fx"
cat >"$NOISE_FX" <<'FX'
texture BackBufferTex : COLOR;
sampler BackBuffer { Texture = BackBufferTex; };
void VS(uint id : SV_VertexID, out float4 position : SV_Position, out float2 texcoord : TEXCOORD)
{
    texcoord = float2((id == 2) ? 2.0 : 0.0, (id == 1) ? 2.0 : 0.0);
    position = float4(texcoord * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}
float hash(float2 p) { return frac(sin(dot(p, float2(12.9898, 78.233))) * 43758.5453); }
float4 PS(float4 position : SV_Position, float2 texcoord : TEXCOORD) : SV_Target
{
    return float4(saturate(tex2D(BackBuffer, texcoord).rgb + (hash(floor(position.xy)) - 0.5) * 0.10), 1.0);
}
technique Noise { pass { VertexShader = VS; PixelShader = PS; } }
FX
# vkcube draws the same picture at the same frame, the screenshots of every case show frame 40
for case in "cas-default|effects=cas" \
    "cas-1.0|effects=cas;casSharpness=1.0" \
    "cas-2.5|effects=cas;casSharpness=2.5" \
    "cas-luma|effects=cas;casSharpness=1.0;casLumaOnly=on" \
    "cas-antihalo|effects=cas;casSharpness=2.0;casAntiHalo=1.0" \
    "noise|effects=noise" \
    "noise-cas|effects=noise:cas;casSharpness=1.0" \
    "noise-cas-denoise|effects=noise:cas;casSharpness=1.0;casDenoise=1.0" \
    "noise-cas-all|effects=noise:cas;casSharpness=2.0;casDenoise=1.0;casAntiHalo=0.5;casLumaOnly=on" \
    "dls-denoise-0|effects=dls;dlsDenoise=0.0" \
    "dls-denoise-1|effects=dls;dlsDenoise=1.0"; do
    name="${case%%|*}"
    log="$WORK/sharpening-$name.log"
    VKPOST_CONFIG="${case#*|};noise=$NOISE_FX;osd=off;screenshotAtFrame=40;screenshotOriginal=on;screenshotDir=$SHARP/$name" \
        VKPOST_CONFIG_FILE="" timeout 120 vkcube --width 512 --height 384 --c 45 >"$log" 2>&1
    check_log "sharpening-$name" $? "$log"
done
if python3 -c 'import numpy, PIL' 2>/dev/null; then
    output="$(python3 "$SRC_DIR/tests/check_sharpening.py" "$SHARP")"
    echo "$output"
    PASSED=$((PASSED + $(grep -c '^PASS' <<<"$output")))
    FAILED=$((FAILED + $(grep -c '^FAIL' <<<"$output")))
    while read -r name; do FAILED_NAMES+=("$name"); done < <(grep '^FAIL' <<<"$output" | awk '{print $2}' | tr -d ':')
else
    echo "== skipping the sharpening image checks (needs python3 with numpy and Pillow)"
fi

if [ -n "${RESHADE_SHADERS:-}" ]; then
    # RESHADE_SHADERS: one or more shader collections separated by :, each searched for .fx files.
    # All collections are search paths for includes and textures, like ReShade's search paths ending in **
    IFS=':' read -r -a collections <<<"$RESHADE_SHADERS"
    search_paths=""
    for collection in "${collections[@]}"; do
        search_paths+="${search_paths:+:}$collection/**"
    done
    for collection in "${collections[@]}"; do
        echo "== ReShade shaders from $collection"
        while IFS= read -r fx; do
            name="reshade-$(basename "$collection")-$(basename "$fx" .fx)"
            if grep -qx "$(basename "$fx")" "$SRC_DIR/tests/reshade-excluded.txt" 2>/dev/null; then
                echo "SKIP  $name (excluded, see tests/reshade-excluded.txt)"
                continue
            fi
            log="$WORK/$name.log"
            VKPOST_CONFIG="effects=shader;shader=$fx;reshadeTexturePath=$search_paths;reshadeIncludePath=$search_paths" \
                timeout 120 vkcube --c 5 >"$log" 2>&1
            code=$?
            if grep -qx "$(basename "$fx")" "$SRC_DIR/tests/reshade-expected-skips.txt" 2>/dev/null; then
                # shaders that are invalid or use features vkPost doesn't support yet must be skipped cleanly
                check_log "$name (expected skip)" $code "$log" 'could not be loaded'
            else
                check_log "$name" $code "$log"
            fi
        done < <(find "$collection" -name '*.fx' | sort)
    done
fi

# whether librashader is installed, for the RetroArch shader tests; LIBRASHADER_REQUIRED=1 fails them without it
librashader_installed() {
    local dir
    for dir in ${LD_LIBRARY_PATH:+${LD_LIBRARY_PATH//:/ }}; do
        ls "$dir"/librashader.so* >/dev/null 2>&1 && return 0
    done
    ldconfig -p 2>/dev/null | grep -q 'librashader\.so'
}

# retroarch_color <name> <VKPOST_CONFIG> <expected r,g,b>: a screenshot at the eighth frame has that color (within 3)
retroarch_color() {
    local name="$1" config="$2" expected="$3"
    local log="$WORK/$name.log" shots="$WORK/$name-shots" color=""
    VKPOST_CONFIG="$config;screenshotDir=$shots;screenshotAtFrame=8" timeout 120 vkcube --c 14 --width 160 --height 120 >"$log" 2>&1
    local code=$?
    local shot
    shot="$(ls "$shots"/*.png 2>/dev/null | head -n1)"
    [ -n "$shot" ] && color="$(convert "$shot" -colorspace sRGB -format '%[fx:int(255*mean.r+0.5)],%[fx:int(255*mean.g+0.5)],%[fx:int(255*mean.b+0.5)]' info:)"
    if awk -v a="$color" -v b="$expected" 'BEGIN { if (split(a, x, ",") != 3) exit 1; split(b, y, ","); for (i = 1; i <= 3; i++) { d = x[i] - y[i]; if (d < -3 || d > 3) exit 1 } }'; then
        check_log "$name" "$code" "$log"
    else
        echo "FAIL  $name: expected $expected, got '$color'"
        FAILED=$((FAILED + 1))
        FAILED_NAMES+=("$name")
    fi
}

RETROARCH="$SRC_DIR/tests/shaders/retroarch"
if librashader_installed && command -v convert >/dev/null; then
    echo "== RetroArch shader presets (librashader)"
    run_cube retroarch-invert "effects=crt;crt=$RETROARCH/invert.slangp"
    run_cube retroarch-two-passes "effects=crt:cas;crt=$RETROARCH/two-passes.slangp"
    run_cube retroarch-with-depth "effects=smaa:crt;crt=$RETROARCH/two-passes.slangp;smaaEdgeDetection=depth;depthCapture=on"
    VKPOST_DISABLE_MUTABLE_FORMAT=1 run_cube retroarch-no-mutable "effects=crt;crt=$RETROARCH/invert.slangp"
    run_cube retroarch-shader-path "effects=crt;crt=invert.slangp;retroarchShaderPath=/nonexistent:$RETROARCH"
    # fill.slangp fills the picture with the color its parameters say (gray), or with its texture's (magenta);
    # the texture is destroyed with the chain (librashader leaves it, the validation layer reports it at vkDestroyDevice)
    retroarch_color retroarch-fill "effects=crt;crt=$RETROARCH/fill.slangp" "128,128,128"
    retroarch_color retroarch-parameters "effects=crt;crt=$RETROARCH/fill.slangp;crt.FILL_RED=1;crt.FILL_GREEN=0;crt.FILL_BLUE=0" "255,0,0"
    retroarch_color retroarch-parameters-plain "effects=crt;crt=$RETROARCH/fill.slangp;crt.FILL_RED=0;FILL_GREEN=1;crt.FILL_BLUE=1" "0,255,255"
    retroarch_color retroarch-texture "effects=crt;crt=$RETROARCH/fill.slangp;crt.FILL_FROM_LUT=1" "255,0,255"
    # what can't work is skipped with a message
    run_cube retroarch-missing-preset "effects=crt:cas;crt=nowhere/none.slangp" "RetroArch shader preset nowhere/none.slangp not found"
    printf 'shaders = 1\nshader0 = missing.slang\n' >"$WORK/broken.slangp"
    run_cube retroarch-broken-preset "effects=crt;crt=$WORK/broken.slangp" 'effect "crt" could not be loaded'
    if ! ldconfig -p 2>/dev/null | grep -q 'librashader\.so'; then
        LD_LIBRARY_PATH="" run_cube retroarch-no-library "effects=crt;crt=$RETROARCH/invert.slangp" "RetroArch shaders need librashader, which isn't installed"
    fi

    # parameters changed while the game runs
    if [ -f "$BUILD_DIR/src/vkpost" ]; then
        log="$WORK/retroarch-live.log"
        shots="$WORK/retroarch-live-shots"
        mkdir -p "$shots"
        export XDG_CACHE_HOME="$WORK/retroarch-cache"
        VKPOST_CONFIG="effects=crt;crt=$RETROARCH/fill.slangp;screenshotDir=$shots" VKPOST_CONFIG_FILE="" \
            timeout 60 vkcube --width 160 --height 120 >"$log" 2>&1 &
        CUBE_PID=$!
        sleep 4
        problems=""
        live_color() {
            local before after
            before="$(ls "$shots" | wc -l)"
            sh "$BUILD_DIR/src/vkpost" screenshot >>"$WORK/retroarch-live-cli.log" 2>&1
            for _ in $(seq 50); do
                after="$(ls "$shots" | wc -l)"
                [ "$after" -gt "$before" ] && break
                sleep 0.1
            done
            sleep 0.3
            convert "$shots/$(ls -t "$shots" | head -n1)" -colorspace sRGB -format '%[fx:int(255*mean.r+0.5)],%[fx:int(255*mean.g+0.5)],%[fx:int(255*mean.b+0.5)]' info: 2>/dev/null
        }
        color="$(live_color)"
        case "$color" in 12[5-9],12[5-9],12[5-9] | 13[01],13[01],13[01]) ;; *) problems+="at first the screenshot is '$color'; " ;; esac
        sh "$BUILD_DIR/src/vkpost" set crt.FILL_BLUE=1 >>"$WORK/retroarch-live-cli.log" 2>&1 || problems+="set failed; "
        sleep 0.5
        color="$(live_color)"
        case "$color" in 12[5-9],12[5-9],25[2-5] | 13[01],13[01],25[2-5]) ;; *) problems+="after vkpost set crt.FILL_BLUE=1 the screenshot is '$color'; " ;; esac
        sh "$BUILD_DIR/src/vkpost" settings | grep -q "crt.FILL_BLUE = 1 .*\[changed, not saved\]" ||
            problems+="vkpost settings: $(sh "$BUILD_DIR/src/vkpost" settings 2>&1 | tr '\n' ' '); "
        sh "$BUILD_DIR/src/vkpost" reset >>"$WORK/retroarch-live-cli.log" 2>&1
        sleep 0.5
        color="$(live_color)"
        case "$color" in 12[5-9],12[5-9],12[5-9] | 13[01],13[01],13[01]) ;; *) problems+="after vkpost reset the screenshot is '$color'; " ;; esac
        kill "$CUBE_PID" 2>/dev/null
        wait "$CUBE_PID" 2>/dev/null
        unset XDG_CACHE_HOME
        if [ -n "$problems" ]; then
            echo "FAIL  retroarch-live: $problems"
            FAILED=$((FAILED + 1))
            FAILED_NAMES+=("retroarch-live")
        else
            check_log retroarch-live 0 "$log"
        fi
    fi

    # real presets, when RETROARCH_SLANG_SHADERS names a copy of https://github.com/libretro/slang-shaders
    for preset in crt/crt-royale.slangp crt/crt-lottes.slangp crt/zfast-crt.slangp crt/crt-geom.slangp ntsc/ntsc-256px-svideo.slangp; do
        [ -n "${RETROARCH_SLANG_SHADERS:-}" ] && [ -f "$RETROARCH_SLANG_SHADERS/$preset" ] || continue
        run_cube "retroarch-$(basename "$preset" .slangp)" "effects=crt;crt=$preset;retroarchShaderPath=$RETROARCH_SLANG_SHADERS"
    done
elif [ -n "${LIBRASHADER_REQUIRED:-}" ]; then
    echo "FAIL  retroarch: librashader not found (LD_LIBRARY_PATH=${LD_LIBRARY_PATH:-})"
    FAILED=$((FAILED + 1))
    FAILED_NAMES+=("retroarch")
else
    echo "== skipping RetroArch shader tests (librashader isn't installed)"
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

    echo "== ReShade uniforms set in the config"
    # a self-contained shader without samplers that fills the screen with a uniform's color
    # (gray unless TestEnable is set, then TestColor, which is blue unless the config sets it)
    UNIFORM_FX="$WORK/Uniform.fx"
    cat >"$UNIFORM_FX" <<'FX'
uniform float3 TestColor < ui_type = "color"; > = float3(0.0, 0.0, 1.0);
uniform bool TestEnable = false;
void VS(uint id : SV_VertexID, out float4 position : SV_Position, out float2 texcoord : TEXCOORD)
{
    texcoord = float2((id == 2) ? 2.0 : 0.0, (id == 1) ? 2.0 : 0.0);
    position = float4(texcoord * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}
float4 PS(float4 position : SV_Position, float2 texcoord : TEXCOORD) : SV_Target
{
    return float4(TestEnable ? TestColor : float3(0.5, 0.5, 0.5), 1.0);
}
technique Uniform { pass { VertexShader = VS; PixelShader = PS; } }
FX
    for variant in "default::gray" "bool:TestEnable=true:blue" "vector:TestEnable=True;TestColor=1.0, 0.0, 0.0:red" \
        "partial-vector:TestEnable=yes;TestColor=0.0,1.0:cyan"; do
        IFS=':' read -r label settings expected <<<"$variant"
        log="$WORK/uniform-$label.log"
        VKPOST_CONFIG="effects=uni;uni=$UNIFORM_FX;$settings" VKPOST_CONFIG_FILE="" \
            timeout 60 vkcube --width 160 --height 120 >"$log" 2>&1 &
        CUBE_PID=$!
        sleep 4
        WID="$(cube_window)"
        color=""
        if [ -n "$WID" ]; then
            timeout 20 import -window "$WID" "$WORK/uniform.png" &&
                color=$(convert "$WORK/uniform.png" -colorspace sRGB -format '%[fx:int(255*mean.r)],%[fx:int(255*mean.g)],%[fx:int(255*mean.b)]' info:)
        fi
        kill "$CUBE_PID" 2>/dev/null
        wait "$CUBE_PID" 2>/dev/null
        case "$expected:$color" in
            # 0.5 is 128 on a UNORM swapchain and about 188 on an sRGB one
            gray:12[0-9],12[0-9],12[0-9] | gray:18[0-9],18[0-9],18[0-9] | blue:0,0,25[0-5] | red:25[0-5],0,0 | cyan:0,25[0-5],25[0-5])
                check_log "uniform-$label" 0 "$log" ;;
            *)
                echo "FAIL  uniform-$label: expected $expected, got '$color'"
                FAILED=$((FAILED + 1))
                FAILED_NAMES+=("uniform-$label") ;;
        esac
    done

    echo "== shader hot reload: saving a file the shader includes rebuilds it while the game runs"
    HOT_DIR="$WORK/hot"
    mkdir -p "$HOT_DIR"
    printf '#define HOT_COLOR float3(0.5, 0.5, 0.5)\n' >"$HOT_DIR/HotColor.fxh"
    sed -e 's/uniform float3 TestColor.*//' -e 's/uniform bool TestEnable.*/#include "HotColor.fxh"/' \
        -e 's/return float4(TestEnable ? TestColor : float3(0.5, 0.5, 0.5), 1.0);/return float4(HOT_COLOR, 1.0);/' "$UNIFORM_FX" >"$HOT_DIR/Hot.fx"
    log="$WORK/hot-reload.log"
    VKPOST_LOG_LEVEL=info VKPOST_CONFIG="effects=hot;hot=$HOT_DIR/Hot.fx" VKPOST_CONFIG_FILE="" \
        timeout 60 vkcube --width 160 --height 120 >"$log" 2>&1 &
    CUBE_PID=$!
    sleep 4
    WID="$(cube_window)"
    before=$(saturation "$WID")
    # saved like an editor does
    printf '#define HOT_COLOR float3(1.0, 0.0, 0.0)\n' >"$HOT_DIR/HotColor.fxh.new" && mv "$HOT_DIR/HotColor.fxh.new" "$HOT_DIR/HotColor.fxh"
    sleep 3
    after=$(saturation "$WID")
    kill "$CUBE_PID" 2>/dev/null
    wait "$CUBE_PID" 2>/dev/null
    if is_gray "$before" && ! is_gray "$after" && grep -q "file changed: $HOT_DIR/HotColor.fxh" "$log"; then
        check_log hot-reload 0 "$log"
    else
        echo "FAIL  hot-reload: saturation $before before, $after after saving the include; $(grep -m1 'file changed' "$log")"
        FAILED=$((FAILED + 1))
        FAILED_NAMES+=("hot-reload")
    fi

    echo "== control from outside (vkpost status, preset, screenshot, off, set, reset)"
    # Uniform.fx in gray, and blue in the preset [blue]; the screenshots that vkpost asks for show which is on
    if [ -f "$BUILD_DIR/src/vkpost" ]; then
        log="$WORK/remote-control.log"
        CONTROL_SHOTS="$WORK/control-shots"
        mkdir -p "$CONTROL_SHOTS"
        printf 'effects = uni\nuni = %s\nscreenshotDir = %s\n[blue]\nTestEnable = true\n' "$UNIFORM_FX" "$CONTROL_SHOTS" >"$WORK/control.conf"
        export XDG_CACHE_HOME="$WORK/cache"
        VKPOST_CONFIG_FILE="$WORK/control.conf" timeout 60 vkcube --width 160 --height 120 >"$log" 2>&1 &
        CUBE_PID=$!
        sleep 4
        problems=""
        shot_color() {
            local before after
            before="$(ls "$CONTROL_SHOTS" | wc -l)"
            sh "$BUILD_DIR/src/vkpost" screenshot >>"$WORK/remote-control-cli.log" 2>&1
            for _ in $(seq 50); do
                after="$(ls "$CONTROL_SHOTS" | wc -l)"
                [ "$after" -gt "$before" ] && break
                sleep 0.1
            done
            sleep 0.3 # written by a thread of its own
            convert "$CONTROL_SHOTS/$(ls -t "$CONTROL_SHOTS" | head -n1)" -colorspace sRGB -format '%[fx:int(255*mean.r)],%[fx:int(255*mean.g)],%[fx:int(255*mean.b)]' info: 2>/dev/null
        }
        status="$(sh "$BUILD_DIR/src/vkpost" status 2>&1)"
        case "$status" in
            "vkcube (Vulkan, pid "*"): effects on, preset default (presets: blue), effects: uni") ;;
            *) problems+="status: $status; " ;;
        esac
        sh "$BUILD_DIR/src/vkpost" preset blue --app vkcube >>"$WORK/remote-control-cli.log" 2>&1 || problems+="preset blue failed; "
        color="$(shot_color)"
        case "$color" in 0,0,25[0-5]) ;; *) problems+="the preset blue's screenshot is '$color'; " ;; esac
        sh "$BUILD_DIR/src/vkpost" off >>"$WORK/remote-control-cli.log" 2>&1 || problems+="off failed; "
        color="$(shot_color)"
        case "$color" in 0,0,25[0-5] | "") problems+="with the effects off the screenshot is '$color'; " ;; esac
        sh "$BUILD_DIR/src/vkpost" status | grep -q "effects off, preset blue" || problems+="status after: $(sh "$BUILD_DIR/src/vkpost" status 2>&1); "
        # a setting changed while the game runs: the shader is built again with it, `vkpost settings` shows it
        sh "$BUILD_DIR/src/vkpost" on >>"$WORK/remote-control-cli.log" 2>&1
        sh "$BUILD_DIR/src/vkpost" set uni.TestColor=1,0,0 >>"$WORK/remote-control-cli.log" 2>&1 || problems+="set failed; "
        sleep 0.5
        color="$(shot_color)"
        case "$color" in 25[0-5],0,0) ;; *) problems+="after vkpost set uni.TestColor=1,0,0 the screenshot is '$color'; " ;; esac
        sh "$BUILD_DIR/src/vkpost" settings | grep -q "uni.TestColor = 1,0,0 .*\[changed, not saved\]" ||
            problems+="vkpost settings: $(sh "$BUILD_DIR/src/vkpost" settings 2>&1 | tr '\n' ' '); "
        sh "$BUILD_DIR/src/vkpost" reset >>"$WORK/remote-control-cli.log" 2>&1
        sleep 0.5
        color="$(shot_color)"
        case "$color" in 0,0,25[0-5]) ;; *) problems+="after vkpost reset the screenshot is '$color'; " ;; esac
        kill "$CUBE_PID" 2>/dev/null
        wait "$CUBE_PID" 2>/dev/null
        unset XDG_CACHE_HOME
        if [ -n "$problems" ]; then
            echo "FAIL  remote-control: $problems"
            FAILED=$((FAILED + 1))
            FAILED_NAMES+=("remote-control")
        else
            check_log remote-control 0 "$log"
        fi
    else
        echo "SKIP  remote-control (no vkpost launcher, the OpenGL version isn't built)"
    fi

    echo "== frames in between and upscaling turned on and off while vkcube runs (it gets a new swapchain each time)"
    if [ -f "$BUILD_DIR/src/vkpost" ]; then
        log="$WORK/live-presentation.log"
        printf 'effects = cas\n' >"$WORK/live.conf"
        export XDG_CACHE_HOME="$WORK/cache-live"
        VKPOST_LOG_LEVEL=info VKPOST_CONFIG_FILE="$WORK/live.conf" timeout 120 vkcube --width 200 --height 160 >"$log" 2>&1 &
        CUBE_PID=$!
        sleep 4
        problems=""
        # live_step <vkpost set arguments> <log line to wait for>
        live_step() {
            local settings="$1" expected="$2" count
            count="$(grep -c "$expected" "$log")"
            sh "$BUILD_DIR/src/vkpost" set $settings >>"$WORK/live-cli.log" 2>&1 || problems+="set $settings failed; "
            for _ in $(seq 150); do
                [ "$(grep -c "$expected" "$log")" -gt "$count" ] && return 0
                sleep 0.1
            done
            problems+="after set $settings no '$expected'; "
        }
        live_step "frameGeneration=on" "frame generation (2x the game's frames)"
        live_step "frameGeneration=off crtBeam=on crtBeamFrames=3" "the CRT beam simulator (3x the game's frames)"
        live_step "crtBeam=off bfi=on" "black frame insertion (2x the game's frames)"
        live_step "bfi=off upscale=fsr renderScale=0.5" "upscale: the game renders at 100x80, upscaled to 200x160"
        live_step "frameGeneration=on" "frame generation (2x the game's frames)"
        live_step "frameGeneration=4" "frame generation (4x the game's frames)"
        live_step "frameGeneration=adaptive upscale=temporal" "adaptive frame generation (up to 4x the game's frames)"
        live_step "frameGeneration=off" "frame generation off"
        live_step "renderScale=0.75" "upscale: the game renders at 150x120, upscaled to 200x160"
        live_step "upscale=off" "upscale off"
        live_step "supersampling=2" "supersampling: the game renders at 400x320, scaled down to 200x160"
        live_step "supersampling=1.5" "supersampling: the game renders at 300x240, scaled down to 200x160"
        live_step "supersamplingSharpness=1" "settings applied"
        live_step "supersampling=off upscale=fsr renderScale=0.5" "upscale: the game renders at 100x80, upscaled to 200x160"
        live_step "supersampling=2" "supersampling: the game renders at 400x320, scaled down to 200x160"
        live_step "supersampling=off upscale=off" "supersampling off"
        kill "$CUBE_PID" 2>/dev/null
        wait "$CUBE_PID" 2>/dev/null
        unset XDG_CACHE_HOME
        if [ -n "$problems" ]; then
            echo "FAIL  live-presentation: $problems"
            FAILED=$((FAILED + 1))
            FAILED_NAMES+=("live-presentation")
        else
            check_log live-presentation 0 "$log"
        fi
    fi

    echo "== the mouse in the settings menu, and screenshots into the clipboard"
    if [ -f "$BUILD_DIR/src/vkpost" ] && command -v xdotool >/dev/null && command -v xclip >/dev/null; then
        log="$WORK/mouse.log"
        printf 'effects = cas\nscreenshotClipboard = on\nscreenshotDir = %s\n' "$WORK/clip-shots" >"$WORK/mouse.conf"
        export XDG_CACHE_HOME="$WORK/cache-mouse"
        VKPOST_LOG_LEVEL=info VKPOST_CONFIG_FILE="$WORK/mouse.conf" timeout 120 vkcube --width 640 --height 480 >"$log" 2>&1 &
        CUBE_PID=$!
        sleep 4
        problems=""
        sh "$BUILD_DIR/src/vkpost" menu on >>"$WORK/mouse-cli.log" 2>&1 || problems+="menu on failed; "
        sleep 0.5
        window="$(xwininfo -root -children 2>/dev/null | awk '$1 ~ /^0x/ { print $1; exit }')"
        if [ -n "$window" ]; then
            eval "$(xdotool getwindowgeometry --shell "$window")"
            # the menu's box is 12 pixels from the corner (at the scale of a 480 pixel high window); its fourth line is the
            # second setting, casDenoise: a click selects it, the next one raises it
            xdotool mousemove $((X + 60)) $((Y + 12 + 20 + 20 + 4))
            sleep 0.3
            for _ in 1 2 3; do
                xdotool click 1
                sleep 0.4
            done
            sh "$BUILD_DIR/src/vkpost" settings | grep -q "casDenoise = 0.1 .*\[changed, not saved\]" ||
                problems+="after clicks: $(sh "$BUILD_DIR/src/vkpost" settings 2>&1 | grep casDenoise); "
            # the wheel moves the selection, a right click on the selected row lowers it
            xdotool click 4
            sleep 0.3
            xdotool click 5
            sleep 0.3
            xdotool click 3
            sleep 0.4
            sh "$BUILD_DIR/src/vkpost" settings | grep -q "casDenoise = 0.05 " ||
                problems+="after the wheel and a right click: $(sh "$BUILD_DIR/src/vkpost" settings 2>&1 | grep casDenoise); "
        else
            problems+="no vkcube window; "
        fi
        # a screenshot into the clipboard: the PNG of the file
        count="$(grep -c 'screenshot copied to the clipboard' "$log")"
        sh "$BUILD_DIR/src/vkpost" screenshot >>"$WORK/mouse-cli.log" 2>&1
        for _ in $(seq 50); do
            [ "$(grep -c 'screenshot copied to the clipboard' "$log")" -gt "$count" ] && break
            sleep 0.1
        done
        xclip -selection clipboard -t TARGETS -o 2>/dev/null | grep -q image/png || problems+="the clipboard offers no image/png; "
        xclip -selection clipboard -t image/png -o >"$WORK/clip.png" 2>/dev/null
        shot="$(ls "$WORK"/clip-shots/*.png 2>/dev/null | head -n 1)"
        if [ -z "$shot" ] || ! cmp -s "$shot" "$WORK/clip.png"; then
            problems+="the clipboard's PNG ($(stat -c %s "$WORK/clip.png" 2>/dev/null) bytes) isn't the screenshot ${shot:-(none)}; "
        fi
        # another application takes the clipboard (vkPost lets it go), then the next screenshot takes it back
        echo "some text" | xclip -selection clipboard -i
        sleep 0.5
        [ "$(xclip -selection clipboard -o 2>/dev/null)" = "some text" ] || problems+="vkPost kept the clipboard from another application; "
        count="$(grep -c 'screenshot copied to the clipboard' "$log")"
        sh "$BUILD_DIR/src/vkpost" screenshot >>"$WORK/mouse-cli.log" 2>&1
        for _ in $(seq 50); do
            [ "$(grep -c 'screenshot copied to the clipboard' "$log")" -gt "$count" ] && break
            sleep 0.1
        done
        xclip -selection clipboard -t image/png -o >"$WORK/clip2.png" 2>/dev/null
        shot="$(ls -t "$WORK"/clip-shots/*.png 2>/dev/null | head -n 1)"
        if [ -z "$shot" ] || ! cmp -s "$shot" "$WORK/clip2.png"; then
            problems+="after another application's copy, the clipboard's PNG ($(stat -c %s "$WORK/clip2.png" 2>/dev/null) bytes) isn't the new screenshot ${shot:-(none)}; "
        fi
        kill "$CUBE_PID" 2>/dev/null
        wait "$CUBE_PID" 2>/dev/null
        unset XDG_CACHE_HOME
        if [ -n "$problems" ]; then
            echo "FAIL  menu-mouse-clipboard: $problems"
            FAILED=$((FAILED + 1))
            FAILED_NAMES+=("menu-mouse-clipboard")
        else
            check_log menu-mouse-clipboard 0 "$log"
        fi
    else
        echo "SKIP  menu-mouse-clipboard (needs the vkpost launcher, xdotool and xclip)"
    fi

    echo "== the performance mode leaves out effects while the game is too slow"
    # with a frame rate that can't be reached every effect goes that isn't there for the colors (the picture stays gray);
    # with one that is reached at once they come back
    for variant in "vulkan|vkcube --width 640 --height 480|smaa:color:dls" "vulkan-last|vkcube --width 640 --height 480|color:cas" \
        "opengl|env LD_PRELOAD=${SANITIZER_PRELOAD:+$SANITIZER_PRELOAD:}$BUILD_DIR/src/libvkpost-gl.so $BUILD_DIR/tests/vkpost-gl-test-app --size 640x480 --frames 1000000000|smaa:color:dls"; do
        IFS='|' read -r label command chain <<<"$variant"
        [ "$label" = opengl ] && [ ! -x "$BUILD_DIR/tests/vkpost-gl-test-app" ] && continue
        log="$WORK/performance-$label.log"
        printf 'effects = %s\ncolorSaturation = 0\nosd = off\nperformanceTarget = 100000\n' "$chain" >"$WORK/performance.conf"
        export XDG_CACHE_HOME="$WORK/cache-performance-$label"
        # shellcheck disable=SC2086 # a command and its arguments
        VKPOST_LOG_LEVEL=info VKPOST_CONFIG_FILE="$WORK/performance.conf" timeout 120 $command >"$log" 2>&1 &
        APP_PID=$!
        problems=""
        expected="$(tr ':' '\n' <<<"$chain" | grep -v color | paste -sd, -)"
        paused() { sed -n 's/^paused=//p' "$XDG_CACHE_HOME"/vkPost/control/*/state 2>/dev/null; }
        for _ in $(seq 60); do
            sleep 0.5
            [ "$(paused)" = "$expected" ] && break
        done
        [ "$(paused)" = "$expected" ] || problems+="left out: \"$(paused)\" instead of \"$expected\"; "
        sleep 0.5
        import -window root -crop 300x300+50+50 "$WORK/performance.png" 2>/dev/null
        saturation="$(convert "$WORK/performance.png" -colorspace HSL -format '%[fx:mean.g < 0.02 ? 1 : 0]' info: 2>/dev/null)"
        [ "$saturation" = 1 ] || problems+="the picture isn't gray, color was left out; "
        printf 'effects = %s\ncolorSaturation = 0\nosd = off\nperformanceTarget = 1\n' "$chain" >"$WORK/performance.conf"
        sleep 2
        [ -z "$(paused)" ] || problems+="with a target that is reached still left out: $(paused); "
        kill "$APP_PID" 2>/dev/null
        wait "$APP_PID" 2>/dev/null
        unset XDG_CACHE_HOME
        if [ -n "$problems" ]; then
            echo "FAIL  performance-$label: $problems"
            FAILED=$((FAILED + 1))
            FAILED_NAMES+=("performance-$label")
        else
            check_log "performance-$label" 0 "$log"
        fi
    done

    echo "== the game doesn't get the settings menu's keys and clicks"
    if [ -f "$BUILD_DIR/src/vkpost" ] && command -v xdotool >/dev/null && command -v xev >/dev/null; then
        # what a window gets, seen with xev: got <name>, since the last call
        menu_events=0
        menu_got() {
            sleep 0.5
            got="$(tail -n "+$((menu_events + 1))" "$WORK/menu-events.log" |
                awk '/^(KeyPress|KeyRelease|ButtonPress|ButtonRelease) /{ type = $1 } /keysym/{ sub(/\)?,$/, "", $7); print type, $7 } / button [0-9]/{ for (i = 1; i < NF; i++) if ($i == "button") print type, $(i + 1) }' |
                tr -d ',)' | paste -sd, -)"
            menu_events="$(wc -l <"$WORK/menu-events.log")"
        }
        # expect_menu <expected> <what>
        expect_menu() { menu_got; [ "$got" = "$1" ] || problems+="$2: the game got \"$got\" instead of \"$1\"; "; }
        CLICK="ButtonPress 1,ButtonRelease 1"
        DOWN="KeyPress Down,KeyRelease Down"
        for variant in "vulkan|vkcube --width 640 --height 480|" "vulkan-off|vkcube --width 640 --height 480|menuBlocksGame = off" \
            "opengl|env LD_PRELOAD=${SANITIZER_PRELOAD:+$SANITIZER_PRELOAD:}$BUILD_DIR/src/libvkpost-gl.so $BUILD_DIR/tests/vkpost-gl-test-app --frames 1000000000|fpsLimit = 60"; do
            IFS='|' read -r label command extra <<<"$variant"
            [ "$label" = opengl ] && [ ! -x "$BUILD_DIR/tests/vkpost-gl-test-app" ] && continue
            log="$WORK/menu-$label.log"
            printf 'effects = cas\n%s\n' "$extra" >"$WORK/menu.conf"
            export XDG_CACHE_HOME="$WORK/cache-menu-$label"
            # shellcheck disable=SC2086 # a command and its arguments
            VKPOST_LOG_LEVEL=info VKPOST_CONFIG_FILE="$WORK/menu.conf" timeout 120 $command >"$log" 2>&1 &
            APP_PID=$!
            sleep 4
            problems=""
            window="$(xwininfo -root -children 2>/dev/null | awk '$1 ~ /^0x/ { print $1; exit }')"
            eval "$(xdotool getwindowgeometry --shell "$window")"
            xdotool windowfocus "$window" mousemove $((X + 200)) $((Y + 200))
            xev -id "$window" >"$WORK/menu-events.log" 2>&1 &
            XEV_PID=$!
            sleep 0.5
            menu_got
            xdotool key Down click 1
            expect_menu "$DOWN,$CLICK" "without the menu"
            sh "$BUILD_DIR/src/vkpost" menu on >/dev/null 2>&1 || problems+="menu on failed; "
            menu_got
            xdotool keydown Down sleep 0.1 keyup Down click 1
            if [ "$label" = vulkan-off ]; then
                expect_menu "$DOWN,$CLICK" "with menuBlocksGame = off"
            else
                expect_menu "" "with the menu"
                xdotool key j
                expect_menu "KeyPress j,KeyRelease j" "another key with the menu"
                # let go of while a key of the menu is down: it must not stay down for the game
                xdotool keydown j sleep 0.2 keydown Up sleep 0.2 keyup j sleep 0.2 keyup Up
                expect_menu "KeyPress j,KeyRelease j" "another key together with one of the menu's"
                printf 'effects = cas\n%s\nmenuBlocksGame = off\n' "$extra" >"$WORK/menu.conf" # reloads
                sleep 1.5
                menu_got
                xdotool key Down
                expect_menu "$DOWN" "after menuBlocksGame = off with the menu open"
                printf 'effects = cas\n%s\n' "$extra" >"$WORK/menu.conf"
                sleep 1.5
                menu_got
                xdotool key Down
                expect_menu "" "after menuBlocksGame = on with the menu open"
            fi
            sh "$BUILD_DIR/src/vkpost" menu off >/dev/null 2>&1
            menu_got
            xdotool key Down click 1
            expect_menu "$DOWN,$CLICK" "after the menu"
            kill "$XEV_PID" "$APP_PID" 2>/dev/null
            wait "$XEV_PID" "$APP_PID" 2>/dev/null
            unset XDG_CACHE_HOME
            if [ -n "$problems" ]; then
                echo "FAIL  menu-input-$label: $problems"
                FAILED=$((FAILED + 1))
                FAILED_NAMES+=("menu-input-$label")
            else
                check_log "menu-input-$label" 0 "$log"
            fi
        done
    else
        echo "SKIP  menu-input (needs the vkpost launcher, xdotool and xev)"
    fi

    echo "== ReShade presets and techniques"
    # fills with one color per technique; the last technique that runs decides the color. Defines.fx shows its
    # preprocessor definitions, Uniform.fx (above) its uniforms
    cat >"$WORK/Fill.fx" <<'FX'
void VS(uint id : SV_VertexID, out float4 position : SV_Position, out float2 texcoord : TEXCOORD)
{
    texcoord = float2((id == 2) ? 2.0 : 0.0, (id == 1) ? 2.0 : 0.0);
    position = float4(texcoord * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}
float4 RedPS(float4 position : SV_Position, float2 texcoord : TEXCOORD) : SV_Target { return float4(1.0, 0.0, 0.0, 1.0); }
float4 GreenPS(float4 position : SV_Position, float2 texcoord : TEXCOORD) : SV_Target { return float4(0.0, 1.0, 0.0, 1.0); }
technique Red { pass { VertexShader = VS; PixelShader = RedPS; } }
technique Green { pass { VertexShader = VS; PixelShader = GreenPS; } }
FX
    cat >"$WORK/Defines.fx" <<'FX'
#ifndef TEST_RED
#define TEST_RED 0.0
#endif
#ifndef TEST_GREEN
#define TEST_GREEN 0.0
#endif
void VS(uint id : SV_VertexID, out float4 position : SV_Position, out float2 texcoord : TEXCOORD)
{
    texcoord = float2((id == 2) ? 2.0 : 0.0, (id == 1) ? 2.0 : 0.0);
    position = float4(texcoord * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}
float4 PS(float4 position : SV_Position, float2 texcoord : TEXCOORD) : SV_Target { return float4(TEST_RED, TEST_GREEN, 0.0, 1.0); }
technique Defines { pass { VertexShader = VS; PixelShader = PS; } }
FX
    printf 'Techniques=Green@Fill.fx,Red@Fill.fx\r\nTechniqueSorting=Red@Fill.fx,Green@Fill.fx\r\n' >"$WORK/sorted.ini"
    printf 'Techniques=Green@Fill.fx,Red@Fill.fx\n' >"$WORK/unsorted.ini"
    printf 'Techniques=Uniform@Uniform.fx\n[Uniform.fx]\nTestEnable=1\nTestColor=1.000000,0.000000,0.000000\n' >"$WORK/uniform.ini"
    printf 'Techniques=Defines@Defines.fx\nPreprocessorDefinitions=TEST_GREEN=1.0\n[Defines.fx]\nPreprocessorDefinitions=TEST_RED=1.0\n' >"$WORK/defines.ini"
    for variant in "first-technique|fx=$WORK/Fill.fx|red" "chosen-technique|fx=Green@$WORK/Fill.fx|green" \
        "shader-by-name|fx=Green@Fill.fx;reshadeIncludePath=$WORK|green" \
        "preset-sorted|fx=$WORK/sorted.ini;reshadeIncludePath=$WORK|green" \
        "preset-unsorted|fx=$WORK/unsorted.ini;reshadeIncludePath=$WORK|red" \
        "preset-uniforms|fx=$WORK/uniform.ini;reshadeIncludePath=$WORK;TestEnable=false;TestColor=0,0,1|red" \
        "preset-defines|fx=$WORK/defines.ini;reshadeIncludePath=$WORK|yellow" \
        "config-defines|fx=$WORK/Defines.fx;reshadeDefines=TEST_GREEN=1.0|green"; do
        IFS='|' read -r label settings expected <<<"$variant"
        log="$WORK/reshade-$label.log"
        VKPOST_CONFIG="effects=fx;$settings" VKPOST_CONFIG_FILE="" \
            timeout 60 vkcube --width 160 --height 120 >"$log" 2>&1 &
        CUBE_PID=$!
        sleep 4
        WID="$(cube_window)"
        color=""
        if [ -n "$WID" ]; then
            timeout 20 import -window "$WID" "$WORK/reshade.png" &&
                color=$(convert "$WORK/reshade.png" -colorspace sRGB -format '%[fx:int(255*mean.r)],%[fx:int(255*mean.g)],%[fx:int(255*mean.b)]' info:)
        fi
        kill "$CUBE_PID" 2>/dev/null
        wait "$CUBE_PID" 2>/dev/null
        case "$expected:$color" in
            red:25[0-5],0,0 | green:0,25[0-5],0 | yellow:25[0-5],25[0-5],0)
                check_log "reshade-$label" 0 "$log" ;;
            *)
                echo "FAIL  reshade-$label: expected $expected, got '$color'"
                FAILED=$((FAILED + 1))
                FAILED_NAMES+=("reshade-$label") ;;
        esac
    done

    echo "== ReShade compute shaders, 1D and 3D textures, techniques that run once, passes that keep pixels"
    # each technique of the shaders in tests/shaders shows one color if its feature works; "half" is green left, red right
    SHADERS="$SRC_DIR/tests/shaders"
    for variant in "store|Store@$SHADERS/Compute.fx|blue" "render-compute-sample|Invert@$SHADERS/Compute.fx|cyan" \
        "3d-texture|Volume@$SHADERS/Compute.fx|green" "group-shared-atomics|Shared@$SHADERS/Compute.fx|yellow" \
        "storage-mip-level|Level@$SHADERS/Compute.fx|magenta" "reads-back-buffer|Back@$SHADERS/Compute.fx|cyan" \
        "uniforms|Uniform@$SHADERS/Compute.fx;FillColor=0,0,1|blue" "generated-mipmaps|Mips@$SHADERS/Compute.fx|green" \
        "runs-once|$SHADERS/Once.fx|green" "keep-discarded|Discard@$SHADERS/Keep.fx|half" \
        "keep-blended|Blend@$SHADERS/Keep.fx|yellow" "keep-three-writes|Three@$SHADERS/Keep.fx|half" \
        "storage-r8|Narrow@$SHADERS/Compute.fx|red" "windows-include-paths|$SHADERS/WindowsPaths.fx|blue" \
        "1d-textures|$SHADERS/Texture1D.fx|green" "signed-thread-id|SignedId@$SHADERS/Compute.fx|blue"; do
        IFS='|' read -r label settings expected <<<"$variant"
        log="$WORK/compute-$label.log"
        VKPOST_CONFIG="effects=fx;fx=$settings" VKPOST_CONFIG_FILE="" \
            timeout 60 vkcube --width 160 --height 120 >"$log" 2>&1 &
        CUBE_PID=$!
        sleep 5
        WID="$(cube_window)"
        color=""
        if [ -n "$WID" ]; then
            timeout 20 import -window "$WID" "$WORK/compute.png" &&
                color=$(convert "$WORK/compute.png" -colorspace sRGB -format '%[fx:int(255*mean.r)],%[fx:int(255*mean.g)],%[fx:int(255*mean.b)]' info:)
        fi
        kill "$CUBE_PID" 2>/dev/null
        wait "$CUBE_PID" 2>/dev/null
        case "$expected:$color" in
            blue:0,0,25[0-5] | cyan:0,25[0-5],25[0-5] | green:0,25[0-5],0 | yellow:25[0-5],25[0-5],0 | magenta:25[0-5],0,25[0-5] | \
                red:25[0-5],0,0 | half:12[5-9],12[5-9],0)
                check_log "compute-$label" 0 "$log" ;;
            *)
                echo "FAIL  compute-$label: expected $expected, got '$color'"
                FAILED=$((FAILED + 1))
                FAILED_NAMES+=("compute-$label") ;;
        esac
    done

    echo "== interactive: presets, before/after view, screenshots, messages, hold to toggle, per-app config, bypass"

    press() { xdotool keydown "$1"; sleep 0.3; xdotool keyup "$1"; sleep "${2:-2}"; }
    # mean saturation of a region (WxH+X+Y) of a PNG
    region_saturation() { convert "$1" -crop "$2" +repage -colorspace HSL -channel G -separate -format '%[fx:mean]' info:; }
    start_cube() { # <log> [env...]: starts vkcube in the background, sets WID
        local log="$1"
        shift
        env "$@" VKPOST_LOG_LEVEL=info timeout 120 vkcube --width 320 --height 240 >"$log" 2>&1 &
        CUBE_PID=$!
        sleep 4
        WID="$(cube_window)"
    }
    stop_cube() { kill "$CUBE_PID" 2>/dev/null; wait "$CUBE_PID" 2>/dev/null; }
    # report <name> <problems> <log>
    report() {
        if [ -z "$2" ]; then
            check_log "$1" 0 "$3"
        else
            echo "FAIL  $1: $2"
            FAILED=$((FAILED + 1))
            FAILED_NAMES+=("$1")
        fi
    }

    SHOTS="$WORK/shots"
    cat >"$WORK/features.conf" <<CONF
effects = cas
presetKey = F9
splitKey = F11
screenshotKey = F12
screenshotDir = $SHOTS
screenshotOriginal = on
osd = off
[gray]
effects = color
colorSaturation = 0
CONF
    log="$WORK/features.log"
    start_cube "$log" VKPOST_CONFIG_FILE="$WORK/features.conf" VKPOST_CONFIG=""
    problems=""
    [ -n "$WID" ] || problems+="vkcube window not found (crashed?); "
    s=$(saturation "$WID"); is_gray "$s" && problems+="default preset is gray; "
    press F9
    s=$(saturation "$WID"); is_gray "$s" || problems+="preset key did not switch to the gray preset (saturation $s); "
    grep -q 'preset gray: color' "$log" || problems+="no preset message; "
    press F9
    s=$(saturation "$WID"); is_gray "$s" && problems+="preset key did not switch back to the default; "
    press F9
    press F11
    if [ -n "$WID" ] && timeout 20 import -window "$WID" "$WORK/split.png"; then
        # above the labels at the bottom: the "vkPost" one is red
        left=$(region_saturation "$WORK/split.png" 150x180+0+0)
        right=$(region_saturation "$WORK/split.png" 150x180+170+0)
        awk -v l="$left" -v r="$right" 'BEGIN { exit !(l > 0.02 && r < 0.01) }' \
            || problems+="split view: left half should be in color, right half gray (left $left, right $right); "
    fi
    press F12 3
    processed=$(find "$SHOTS" -name 'vkcube_*.png' ! -name '*_original.png' 2>/dev/null | head -n1)
    original=$(find "$SHOTS" -name 'vkcube_*_original.png' 2>/dev/null | head -n1)
    if [ -z "$processed" ] || [ -z "$original" ]; then
        problems+="screenshot files missing ($(ls "$SHOTS" 2>/dev/null | tr '\n' ' ')); "
    else
        [ "$(identify -format '%wx%h' "$processed")" = "320x240" ] || problems+="screenshot has the wrong size; "
        right=$(region_saturation "$processed" 150x240+170+0)
        left=$(region_saturation "$processed" 150x240+0+0)
        awk -v l="$left" -v r="$right" 'BEGIN { exit !(l > 0.02 && r < 0.01) }' \
            || problems+="screenshot doesn't show what's on screen (left $left, right $right); "
        s=$(region_saturation "$original" 150x240+170+0)
        is_gray "$s" && problems+="the original screenshot has effects applied; "
    fi
    grep -q 'screenshot saved: vkcube_' "$log" || problems+="no screenshot message; "
    stop_cube
    report features "$problems" "$log"

    # the message box is drawn: a gray image gets the box with the README's red arrow in the top left corner
    log="$WORK/osd.log"
    start_cube "$log" VKPOST_CONFIG="effects=color;colorSaturation=0;osdOnLaunch=on;osdDuration=60"
    problems=""
    if [ -n "$WID" ] && timeout 20 import -window "$WID" "$WORK/osd.png"; then
        box=$(region_saturation "$WORK/osd.png" 6x7+19+18)
        rest=$(region_saturation "$WORK/osd.png" 300x150+10+80)
        awk -v b="$box" 'BEGIN { exit !(b > 0.2) }' || problems+="no message box drawn (saturation $box); "
        is_gray "$rest" || problems+="the image outside of the message isn't gray ($rest); "
    else
        problems+="vkcube window not found; "
    fi
    grep -q 'vkPost [0-9.]*: color' "$log" || problems+="no launch message; "
    stop_cube
    report osd "$problems" "$log"

    # toggleMode = hold: effects are off only while the key is held
    log="$WORK/hold.log"
    start_cube "$log" VKPOST_CONFIG="effects=color;colorSaturation=0;toggleMode=hold"
    problems=""
    s=$(saturation "$WID"); is_gray "$s" || problems+="effects not applied; "
    xdotool keydown Home; sleep 1.5
    s=$(saturation "$WID"); is_gray "$s" && problems+="holding the toggle key did not show the original; "
    xdotool keyup Home; sleep 1.5
    s=$(saturation "$WID"); is_gray "$s" || problems+="releasing the toggle key did not bring the effects back; "
    stop_cube
    report hold-toggle "$problems" "$log"

    # per-application config: ~/.config/vkPost/apps/vkcube.conf overrides the main config
    APPCONF="$WORK/xdg-config"
    mkdir -p "$APPCONF/vkPost/apps"
    printf 'effects = color\ncolorSaturation = 0\n' >"$APPCONF/vkPost/apps/vkcube.conf"
    log="$WORK/app-config.log"
    start_cube "$log" XDG_CONFIG_HOME="$APPCONF" VKPOST_CONFIG=""
    problems=""
    s=$(saturation "$WID"); is_gray "$s" || problems+="per-app config not applied (saturation $s); "
    grep -q "app config file: $APPCONF/vkPost/apps/vkcube.conf" "$log" || problems+="app config not logged; "
    grep -q 'application: vkcube' "$log" || problems+="application name not detected; "
    stop_cube
    report app-config "$problems" "$log"

    # bypass: nothing is applied, even with depth capture on
    printf 'effects = color\ncolorSaturation = 0\nbypass = on\ndepthCapture = on\n' >"$APPCONF/vkPost/apps/vkcube.conf"
    log="$WORK/bypass.log"
    start_cube "$log" XDG_CONFIG_HOME="$APPCONF" VKPOST_CONFIG=""
    problems=""
    [ -n "$WID" ] || problems+="vkcube window not found; "
    s=$(saturation "$WID"); is_gray "$s" && problems+="effects applied although bypassed; "
    grep -q 'vkPost is bypassed for vkcube' "$log" || problems+="no bypass message; "
    stop_cube
    report bypass "$problems" "$log"
else
    echo "== skipping interactive tests (needs xdotool, x11-utils and ImageMagick)"
fi

# vkcube-wayland is gone in newer vulkan-tools (Ubuntu 26.04), where vkcube picks the window system with --wsi
WL_CUBE=()
if vkcube --help 2>&1 | grep -q -- '--wsi'; then
    WL_CUBE=(vkcube --wsi wayland)
elif command -v vkcube-wayland >/dev/null; then
    WL_CUBE=(vkcube-wayland)
fi
if command -v sway >/dev/null && command -v wtype >/dev/null && command -v grim >/dev/null && [ ${#WL_CUBE[@]} -gt 0 ] \
    && command -v convert >/dev/null; then
    echo "== native Wayland: toggle key through a Wayland keyboard"

    WL_RUNTIME="$WORK/wayland"
    mkdir -p "$WL_RUNTIME"
    chmod 700 "$WL_RUNTIME"
    printf 'output HEADLESS-1 mode --custom 640x480@75Hz\ndefault_border none\nxwayland disable\n' >"$WORK/sway.conf"
    env -u DISPLAY XDG_RUNTIME_DIR="$WL_RUNTIME" WLR_BACKENDS=headless WLR_LIBINPUT_NO_DEVICES=1 WLR_RENDERER=pixman \
        sway -c "$WORK/sway.conf" >"$WORK/sway.log" 2>&1 &
    SWAY_PID=$!
    sleep 3
    WL_SOCKET="$(cd "$WL_RUNTIME" && ls wayland-* 2>/dev/null | grep -v lock | head -n1)"

    wl_saturation() {
        XDG_RUNTIME_DIR="$WL_RUNTIME" WAYLAND_DISPLAY="$WL_SOCKET" grim "$WORK/wl.png" &&
            convert "$WORK/wl.png" -colorspace HSL -channel G -separate -format '%[fx:mean]' info:
    }

    log="$WORK/wayland.log"
    problems=""
    if [ -z "$WL_SOCKET" ]; then
        problems+="sway did not start; "
    else
        env -u DISPLAY XDG_RUNTIME_DIR="$WL_RUNTIME" WAYLAND_DISPLAY="$WL_SOCKET" VKPOST_LOG_LEVEL=info \
            VKPOST_CONFIG="effects=grain:color;grainIntensity=1;colorSaturation=0;screenshotKey=F9;screenshotClipboard=on;screenshotDir=$WORK/wl-shots" timeout 60 "${WL_CUBE[@]}" >"$log" 2>&1 &
        CUBE_PID=$!
        sleep 4
        s=$(wl_saturation); is_gray_wl() { awk -v s="$1" 'BEGIN { exit !(s < 0.01) }'; }
        is_gray_wl "$s" || problems+="color effect not applied (saturation $s); "
        # wtype's first key gets evdev code 1, which vkcube treats as Escape: hold a harmless key in that slot, until vkcube
        # is done (its release when wtype ends would close vkcube)
        XDG_RUNTIME_DIR="$WL_RUNTIME" WAYLAND_DISPLAY="$WL_SOCKET" \
            wtype -P a -s 1000 -P Home -s 300 -p Home -s 2500 -P Home -s 300 -p Home -s 3500 -P Home -p Home -s 40000 &
        KEYS_PID=$!
        sleep 2.5
        s=$(wl_saturation)
        is_gray_wl "$s" && problems+="Wayland toggle key did not disable effects; "
        sleep 2.8
        s=$(wl_saturation)
        is_gray_wl "$s" || problems+="Wayland toggle key did not enable effects again; "
        grep -q 'effects off' "$log" || problems+="no toggle message; "
        # a tap with the release right after the press, so that both arrive before the next frame
        sleep 3.3
        s=$(wl_saturation)
        is_gray_wl "$s" && problems+="a short tap of the Wayland toggle key was missed; "
        sleep 1
        # a screenshot into the Wayland clipboard (wl_data_device): what wl-paste gets is the PNG of the file (a is in the
        # slot of Escape again: it stays down until vkcube is done, its release when wtype ends would close vkcube)
        if command -v wl-paste >/dev/null; then
            # the effects on again (the tap turned them off): the screenshot has the grain
            XDG_RUNTIME_DIR="$WL_RUNTIME" sh "$BUILD_DIR/src/vkpost" on >"$WORK/wl-cli.log" 2>&1
            sleep 0.5
            XDG_RUNTIME_DIR="$WL_RUNTIME" WAYLAND_DISPLAY="$WL_SOCKET" wtype -P a -s 200 -P F9 -s 300 -p F9 -s 20000 &
            WTYPE_PID=$!
            for _ in $(seq 150); do
                grep -q 'screenshot copied to the clipboard' "$log" && break
                sleep 0.1
            done
            XDG_RUNTIME_DIR="$WL_RUNTIME" WAYLAND_DISPLAY="$WL_SOCKET" timeout 10 wl-paste --type image/png >"$WORK/wl-clip.png" 2>"$WORK/wl-paste.err"
            shot="$(ls "$WORK"/wl-shots/*.png 2>/dev/null | head -n 1)"
            if [ -z "$shot" ] || ! cmp -s "$shot" "$WORK/wl-clip.png"; then
                problems+="the Wayland clipboard's PNG ($(stat -c %s "$WORK/wl-clip.png" 2>/dev/null) bytes) isn't the screenshot ${shot:-(none)}: $(grep -m1 'clipboard' "$log"), wl-paste: $(tr '\n' ' ' <"$WORK/wl-paste.err"); "
            fi
            # an application that stops reading early (the pipe closed while vkPost writes) leaves the game running: the
            # screenshot of film grain is too big for the pipe's buffer, the pastes read 16 bytes
            [ "$(stat -c %s "$shot" 2>/dev/null || echo 0)" -gt 200000 ] || problems+="the screenshot of grain is small ($(stat -c %s "$shot" 2>/dev/null) bytes; vkpost on: $(tr '\n' ' ' <"$WORK/wl-cli.log")); "
            for _ in 1 2 3; do
                XDG_RUNTIME_DIR="$WL_RUNTIME" WAYLAND_DISPLAY="$WL_SOCKET" timeout 10 wl-paste --type image/png 2>/dev/null | head -c 16 >/dev/null
            done
            sleep 0.5
            kill -0 "$CUBE_PID" 2>/dev/null || problems+="vkcube ended after a paste that stopped reading early; "
            kill "$WTYPE_PID" 2>/dev/null
            wait "$WTYPE_PID" 2>/dev/null
        fi
        kill "$CUBE_PID" 2>/dev/null
        wait "$CUBE_PID" 2>/dev/null
        kill "$KEYS_PID" 2>/dev/null
        wait "$KEYS_PID" 2>/dev/null
    fi
    # upscaling in a native Wayland window, whose size the game chooses: with the size it starts with, with the ones the
    # compositor gives it later, and turned off and on again
    upscale_log="$WORK/wayland-upscale.log"
    SWAY_IPC="$(find "$WL_RUNTIME" -name 'sway-ipc*' -print -quit)"
    if [ -n "$WL_SOCKET" ] && [ -n "$SWAY_IPC" ] && command -v swaymsg >/dev/null; then
        upscale_config() { printf 'effects = color\ncolorSaturation = 0\nosd = off\n%s\n' "$1" >"$WORK/wl-upscale.conf"; }
        # expect_upscale <last line of the log about it> <what>
        expect_upscale() {
            local line=""
            for _ in $(seq 80); do
                line="$(grep -E '(upscale|supersampling): the game renders|(upscale|supersampling) off' "$upscale_log" | tail -n 1)"
                [[ "$line" == *"$1" ]] && break
                sleep 0.1
            done
            [[ "$line" == *"$1" ]] || problems+="$2: \"$line\" instead of \"$1\"; "
            sleep 0.5
            local corners
            XDG_RUNTIME_DIR="$WL_RUNTIME" WAYLAND_DISPLAY="$WL_SOCKET" grim "$WORK/wl-upscale.png"
            # vkcube's background without its color, in all four corners of the screen
            corners="$(for gravity in NorthWest NorthEast SouthWest SouthEast; do
                convert "$WORK/wl-upscale.png" -gravity "$gravity" -crop 3x3+0+0 -resize 1x1! -format '%[fx:int(255*mean.r)],%[fx:int(255*mean.g)],%[fx:int(255*mean.b)]\n' info:
            done | sort -u)"
            if [ "$(wc -l <<<"$corners")" != 1 ] || [ "$corners" = 0,0,0 ]; then
                problems+="$2: the window's corners are $(tr '\n' ' ' <<<"$corners"); "
            fi
        }
        other_problems="$problems"
        problems=""
        upscale_config $'upscale = fsr\nrenderScale = 0.5'
        env -u DISPLAY XDG_RUNTIME_DIR="$WL_RUNTIME" WAYLAND_DISPLAY="$WL_SOCKET" VKPOST_LOG_LEVEL=info \
            VKPOST_CONFIG_FILE="$WORK/wl-upscale.conf" timeout 90 "${WL_CUBE[@]}" >"$upscale_log" 2>&1 &
        CUBE_PID=$!
        expect_upscale "the game renders at 320x240, upscaled to 640x480" "at the start"
        SWAYSOCK="$SWAY_IPC" swaymsg -q 'output HEADLESS-1 mode --custom 800x600@75Hz'
        expect_upscale "the game renders at 400x300, upscaled to 800x600" "after a resize"
        SWAYSOCK="$SWAY_IPC" swaymsg -q 'output HEADLESS-1 mode --custom 640x480@75Hz'
        expect_upscale "the game renders at 320x240, upscaled to 640x480" "after the resize back"
        upscale_config 'upscale = off'
        expect_upscale "upscale off" "turned off"
        upscale_config $'upscale = nis\nrenderScale = 0.6'
        expect_upscale "the game renders at 384x288, upscaled to 640x480" "turned on again"
        upscale_config 'supersampling = 2'
        expect_upscale "the game renders at 1280x960, scaled down to 640x480" "supersampling"
        SWAYSOCK="$SWAY_IPC" swaymsg -q 'output HEADLESS-1 mode --custom 800x600@75Hz'
        expect_upscale "the game renders at 1600x1200, scaled down to 800x600" "supersampling after a resize"
        SWAYSOCK="$SWAY_IPC" swaymsg -q 'output HEADLESS-1 mode --custom 640x480@75Hz'
        expect_upscale "the game renders at 1280x960, scaled down to 640x480" "supersampling after the resize back"
        upscale_config 'supersampling = off'
        expect_upscale "supersampling off" "supersampling turned off"
        kill "$CUBE_PID" 2>/dev/null
        wait "$CUBE_PID" 2>/dev/null
        if [ -n "$problems" ]; then
            echo "FAIL  wayland-upscale: $problems"
            FAILED=$((FAILED + 1))
            FAILED_NAMES+=("wayland-upscale")
        else
            check_log wayland-upscale 0 "$upscale_log"
        fi
        problems="$other_problems"
    fi

    # The game's Wayland connection: vkPost must not ask for the screens on it, the compositor would name vkPost's
    # wl_output in the events of the game's surfaces, and GE-Proton's Wayland driver crashes on one that it doesn't know
    # (issue #73). vkcube doesn't ask for them, so nothing may; only adaptive frame generation does, on a connection of its
    # own (tests/run-proton-wayland-tests.sh checks that one). Nothing for the clipboard before a screenshot goes there.
    for mode in default adaptive; do
        [ -n "$WL_SOCKET" ] || break
        config="effects=cas;osd=off"
        [ "$mode" = adaptive ] && config="effects=;osd=off;frameGeneration=adaptive"
        env -u DISPLAY XDG_RUNTIME_DIR="$WL_RUNTIME" WAYLAND_DISPLAY="$WL_SOCKET" WAYLAND_DEBUG=1 VKPOST_LOG_LEVEL=info \
            VKPOST_CONFIG="$config" timeout 60 "${WL_CUBE[@]}" --c 120 >"$WORK/wayland-objects-$mode.log" 2>&1
        grep -q 'wl_data_device_manager[@#][0-9]*\.get_data_device' "$WORK/wayland-objects-$mode.log" && problems+="a clipboard object without a screenshot ($mode); "
        grep -qE 'get_toplevel' "$WORK/wayland-objects-$mode.log" || problems+="WAYLAND_DEBUG shows nothing ($mode); "
        if [ "$mode" = adaptive ]; then
            grep -q 'the screen shows 75 frames a second' "$WORK/wayland-objects-$mode.log" || problems+="the refresh rate isn't the screen's 75 Hz; "
        else
            grep -q '"wl_output", [0-9]*, new id' "$WORK/wayland-objects-$mode.log" && problems+="the screens were asked for without a need; "
        fi
    done
    kill "$SWAY_PID" 2>/dev/null
    wait "$SWAY_PID" 2>/dev/null
    if [ -n "$problems" ]; then
        echo "FAIL  wayland: $problems"
        FAILED=$((FAILED + 1))
        FAILED_NAMES+=("wayland")
    else
        check_log wayland 0 "$log"
    fi
else
    echo "== skipping native Wayland test (needs sway, wtype, grim, vkcube with Wayland support and ImageMagick)"
fi

# Auto HDR on an "HDR10" window: tests/hdr_test_layer.c says that an X server of depth 30 has HDR10 for its 10-bit format
# and creates such swapchains as SDR, so what vkPost writes in PQ is on the screen as it is and can be decoded
HDR_LAYER="$BUILD_DIR/tests/libvkpost-test-hdr-layer.so"
if [ -f "$HDR_LAYER" ] && command -v xwd >/dev/null && command -v python3 >/dev/null; then
    echo "== Auto HDR (a fake HDR10 surface)"
    mkdir -p "$WORK/hdr-layer"
    printf '{"file_format_version": "1.1.2", "layer": {"name": "VK_LAYER_VKPOST_test_fake_hdr", "type": "GLOBAL", "library_path": "%s", "api_version": "1.3.0", "implementation_version": "1", "description": "fake HDR10 surfaces", "functions": {"vkGetInstanceProcAddr": "vkPostTestHdr_GetInstanceProcAddr", "vkGetDeviceProcAddr": "vkPostTestHdr_GetDeviceProcAddr"}}}\n' \
        "$HDR_LAYER" >"$WORK/hdr-layer/hdr.json"
    HDR_DISPLAY=""
    for n in $(seq 70 79); do
        if [ ! -e "/tmp/.X11-unix/X$n" ]; then
            Xvfb ":$n" -noreset -screen 0 640x480x30 >/dev/null 2>&1 &
            HDR_XVFB=$!
            HDR_DISPLAY=":$n"
            sleep 2
            break
        fi
    done
    # nits <xwd file>: the green PQ signal of the middle and the brightest pixel of vkcube's window, as nits
    nits() {
        python3 - "$1" <<'PYEOF'
import struct, sys
data = open(sys.argv[1], 'rb').read()
f = struct.unpack('>25I', data[:100])
hs, w, h, bpl, nc = f[0], f[4], f[5], f[12], f[19]
off, order = hs + nc * 12, '<' if f[7] == 0 else '>'
def nits(e):
    m1, m2, c1, c2, c3 = 0.1593017578125, 78.84375, 0.8359375, 18.8515625, 18.6875
    p = e ** (1 / m2)
    return 10000 * (max(p - c1, 0) / (c2 - c3 * p)) ** (1 / m1)
values = []
for y in range(0, h, 2):
    for x in range(0, w, 2):
        (v,) = struct.unpack(order + 'I', data[off + y * bpl + x * 4: off + y * bpl + x * 4 + 4])
        values.append(((v >> 10) & 1023) / 1023)
values.sort()
print('%d %d' % (round(nits(values[len(values) // 2])), round(nits(values[-1]))))
PYEOF
    }
    # hdr_cube <name> <config> <minimum median nits> <maximum median nits> <minimum brightest> <maximum brightest>
    hdr_cube() {
        local name="$1" config="$2" log="$WORK/$1.log"
        DISPLAY="$HDR_DISPLAY" VK_ADD_LAYER_PATH="$WORK/hdr-layer" VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation:VK_LAYER_VKPOST_test_fake_hdr \
            VKPOST_LOG_LEVEL=info VKPOST_CONFIG="$config;fpsLimit=30" timeout 120 vkcube --c 120 >"$log" 2>&1 &
        local cube=$!
        sleep 2.5
        local window
        window="$(DISPLAY="$HDR_DISPLAY" xwininfo -root -children | awk '$1 ~ /^0x/ { print $1; exit }')"
        DISPLAY="$HDR_DISPLAY" xwd -silent -id "${window:-root}" >"$WORK/$name.xwd"
        wait "$cube"
        local code=$?
        read -r median brightest < <(nits "$WORK/$name.xwd")
        local problems=""
        grep -q "autohdr: the window gets an HDR swapchain (HDR10)" "$log" || problems+="no HDR swapchain; "
        [ "$median" -ge "$3" ] && [ "$median" -le "$4" ] || problems+="middle $median nits, not $3 to $4; "
        [ "$brightest" -ge "$5" ] && [ "$brightest" -le "$6" ] || problems+="brightest $brightest nits, not $5 to $6; "
        if [ -n "$problems" ]; then
            echo "FAIL  $name: $problems"
            FAILED=$((FAILED + 1))
            FAILED_NAMES+=("$name")
        else
            check_log "$name" "$code" "$log" "autohdr: the window gets an HDR swapchain"
        fi
    }
    if [ -n "$HDR_DISPLAY" ]; then
        # vkcube's background is 0.2 (5.8 nits at 200 nits paper white, gamma 2.2), its brightest parts near SDR white
        hdr_cube autohdr "effects=cas:autohdr" 5 7 450 1000
        hdr_cube autohdr-peak "effects=autohdr;autoHdrPeakBrightness=400" 5 7 200 400
        hdr_cube autohdr-paper-white "effects=autohdr;autoHdrPaperWhite=100" 2 4 300 1000
        # 0.2 is 11 nits with a gamma of 1.8 (and 3 with 2.6), and 1000 / 200 = 5 times as bright when everything gets brighter
        hdr_cube autohdr-gamma "effects=autohdr;autoHdrGamma=1.8" 10 13 450 1000
        hdr_cube autohdr-gamma-high "effects=autohdr;autoHdrGamma=2.6" 2 4 400 1000
        hdr_cube autohdr-highlights "effects=autohdr;autoHdrHighlights=1" 27 31 700 1000
        # upscaled after Auto HDR's pass, in the HDR10 format
        hdr_cube autohdr-upscale "effects=cas:autohdr;upscale=fsr;renderScale=0.5" 5 7 400 1000
        hdr_cube autohdr-supersampling "effects=cas:autohdr;supersampling=1.5" 5 7 400 1000
        hdr_cube autohdr-effects-off "effects=autohdr;enableOnLaunch=off" 5 7 100 200
        hdr_cube autohdr-split "effects=taa:autohdr;splitViewOnLaunch=on;screenshotAtFrame=20;screenshotOriginal=on;screenshotDir=$WORK/hdr-shots" 5 7 100 1000
        ls "$WORK"/hdr-shots/*_original.png >/dev/null 2>&1 || { echo "FAIL  autohdr-screenshots: no screenshot"; FAILED=$((FAILED + 1)); FAILED_NAMES+=("autohdr-screenshots"); }
        # the HDR calibration's pattern, asked for while vkcube runs: black, a square at hdrScreenPeak with squares at the
        # brightest signal in it; then the paper white page
        if [ -f "$BUILD_DIR/src/vkpost" ]; then
            log="$WORK/hdr-calibration.log"
            export XDG_CACHE_HOME="$WORK/cache-calibration"
            DISPLAY="$HDR_DISPLAY" VK_ADD_LAYER_PATH="$WORK/hdr-layer" VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation:VK_LAYER_VKPOST_test_fake_hdr \
                VKPOST_LOG_LEVEL=info VKPOST_CONFIG="effects=autohdr;fpsLimit=30;osd=off" timeout 120 vkcube >"$log" 2>&1 &
            cube=$!
            sleep 3
            problems=""
            # shares <xwd file>: the most common nits of the window and how much of it each has
            shares() {
                python3 - "$1" <<'PYEOF'
import collections, struct, sys
data = open(sys.argv[1], 'rb').read()
f = struct.unpack('>25I', data[:100])
hs, w, h, bpl, nc = f[0], f[4], f[5], f[12], f[19]
off, order = hs + nc * 12, '<' if f[7] == 0 else '>'
def nits(e):
    m1, m2, c1, c2, c3 = 0.1593017578125, 78.84375, 0.8359375, 18.8515625, 18.6875
    p = e ** (1 / m2)
    return 10000 * (max(p - c1, 0) / (c2 - c3 * p)) ** (1 / m1)
count = collections.Counter()
for y in range(h):
    for x in range(w):
        (v,) = struct.unpack(order + 'I', data[off + y * bpl + x * 4: off + y * bpl + x * 4 + 4])
        count[round(nits(((v >> 10) & 1023) / 1023))] += 1
print(' '.join('%d:%.3f' % (k, n / (w * h)) for k, n in count.most_common(5)))
PYEOF
            }
            calibration_shot() {
                sh "$BUILD_DIR/src/vkpost" set "$@" >>"$WORK/calibration-cli.log" 2>&1 || problems+="set $* failed; "
                sleep 1.5
                local window
                window="$(DISPLAY="$HDR_DISPLAY" xwininfo -root -children | awk '$1 ~ /^0x/ { print $1; exit }')"
                DISPLAY="$HDR_DISPLAY" xwd -silent -id "${window:-root}" >"$WORK/calibration.xwd"
                shares "$WORK/calibration.xwd"
            }
            # the square is a ninth of the window, its 9 small squares a 49th of it each
            result="$(calibration_shot hdrCalibration=peak hdrScreenPeak=600)"
            python3 -c 'import sys; s = dict((int(k), float(v)) for k, v in (p.split(":") for p in sys.argv[1].split())); sys.exit(not (s.get(0, 0) > 0.8 and 0.08 < s.get(598, s.get(600, s.get(601, s.get(599, 0)))) < 0.13 and 0.015 < s.get(10000, 0) < 0.035))' "$result" ||
                problems+="the peak pattern is $result; "
            result="$(calibration_shot hdrCalibration=paperwhite hdrScreenPaperWhite=150)"
            python3 -c 'import sys; s = dict((int(k), float(v)) for k, v in (p.split(":") for p in sys.argv[1].split())); sys.exit(not (s.get(0, 0) > 0.8 and 0.05 < s.get(150, s.get(149, s.get(151, 0))) < 0.13))' "$result" ||
                problems+="the paper white pattern is $result; "
            # and the game again without it
            result="$(calibration_shot hdrCalibration=off)"
            case "$result" in 0:0.[89]*) problems+="after hdrCalibration=off the window is $result; " ;; esac
            kill "$cube" 2>/dev/null
            wait "$cube" 2>/dev/null
            unset XDG_CACHE_HOME
            if [ -n "$problems" ]; then
                echo "FAIL  hdr-calibration: $problems"
                FAILED=$((FAILED + 1))
                FAILED_NAMES+=("hdr-calibration")
            else
                check_log hdr-calibration 0 "$log"
            fi
        fi
        # turned on and off while the game runs: it is asked to make its swapchain again each time (the test program is
        # built with the sanitizers in a sanitizer build: the driver's threads leave allocations that aren't vkPost's)
        log="$WORK/autohdr-switch.log"
        ASAN_OPTIONS="${ASAN_OPTIONS:-detect_leaks=0:halt_on_error=1}" DISPLAY="$HDR_DISPLAY" VK_ADD_LAYER_PATH="$WORK/hdr-layer" VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation:VK_LAYER_VKPOST_test_fake_hdr \
            VKPOST_LOG_LEVEL=info VKPOST_CONFIG_FILE="$WORK/switch.conf" timeout 120 "$BUILD_DIR/tests/vkpost-autohdr-switch-test" "$WORK/switch.conf" >"$log" 2>&1
        code=$?
        if [ "$code" -ne 0 ] || [ "$(grep -c 'autohdr: the window switches to HDR\|autohdr off: the window goes back to SDR' "$log")" -lt 2 ]; then
            echo "FAIL  autohdr-switch: $(grep -m1 recreated "$log")"
            FAILED=$((FAILED + 1))
            FAILED_NAMES+=("autohdr-switch")
        else
            check_log autohdr-switch 0 "$log"
        fi
        # resizes down to 1x1 and config changes between Auto HDR, its formats, other effects, the before/after view and
        # screenshots (taken from the SDR picture before Auto HDR's pass), as fast as the window allows
        log="$WORK/autohdr-stress.log"
        ASAN_OPTIONS="${ASAN_OPTIONS:-detect_leaks=0:halt_on_error=1}" DISPLAY="$HDR_DISPLAY" VK_ADD_LAYER_PATH="$WORK/hdr-layer" \
            VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation:VK_LAYER_VKPOST_test_fake_hdr VKPOST_LOG_LEVEL=info \
            VKPOST_CONFIG_FILE="$WORK/hdr-stress.conf" VKPOST_TEST_SCREENSHOT_DIR="$WORK/hdr-stress-shots" \
            timeout 300 "$BUILD_DIR/tests/vkpost-autohdr-switch-test" "$WORK/hdr-stress.conf" stress >"$log" 2>&1
        code=$?
        shots=$(ls "$WORK"/hdr-stress-shots/*.png 2>/dev/null | wc -l)
        if [ "$(grep -c 'autohdr: the window gets an HDR swapchain' "$log")" -lt 3 ] || [ "$shots" -lt 2 ]; then
            echo "FAIL  autohdr-stress: $(grep -c 'HDR swapchain' "$log") HDR swapchains, $shots screenshots"
            FAILED=$((FAILED + 1))
            FAILED_NAMES+=("autohdr-stress")
        else
            check_log autohdr-stress "$code" "$log"
        fi
        kill "$HDR_XVFB" 2>/dev/null
    fi
else
    echo "== skipping the Auto HDR tests (needs the test layer of the build, xwd from x11-apps and python3)"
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
