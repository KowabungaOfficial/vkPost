#!/usr/bin/env bash
# Checks that a game goes on when something fails or crashes in vkPost, without effects, and that there is a crash log
# (src/guarded.hpp, src/crash_guard.hpp). tests/fault_test_layer.c sits below vkPost and lets its Vulkan calls fail, or
# crashes in them.
#
#   tests/run-crash-tests.sh <build folder> [every]
#
# With FAULTS_ONLY=1 only the failing calls, without the crashes (for a build with AddressSanitizer, which has its own
# handlers for them).
#
# The build needs -Dtests=true. Lets every <every>th call of vkPost fail, then crash (1: each one, which takes a while;
# default 7).
# Needs vkcube, a Vulkan driver (lavapipe), Xvfb, ImageMagick and xdpyinfo.
set -uo pipefail

BUILD_DIR="$(realpath "${1:?usage: $0 <build folder> [every]}")"
EVERY="${2:-7}"
FAULT_LAYER="$BUILD_DIR/tests/libvkpost-test-fault-layer.so"
[ -f "$FAULT_LAYER" ] || { echo "no $FAULT_LAYER (meson setup -Dtests=true)"; exit 1; }

WORK="$(mktemp -d /tmp/vkpost-crash-tests-XXXXXX)"
XVFB_PID=""
PASSED=0
FAILED=0
cleanup() {
    [ -n "$XVFB_PID" ] && kill "$XVFB_PID" 2>/dev/null
    if [ "$FAILED" = 0 ]; then rm -rf "$WORK"; else echo "logs are in $WORK (kept)"; fi
}
trap cleanup EXIT

# check <name> <problems>
check() {
    if [ -z "$2" ]; then
        echo "PASS  $1"
        PASSED=$((PASSED + 1))
    else
        echo "FAIL  $1: $2"
        FAILED=$((FAILED + 1))
        [ -f "$WORK/$1.log" ] && tail -n 15 "$WORK/$1.log" | sed 's/^/    /'
    fi
}

if [ -z "${DISPLAY:-}" ]; then
    for display in $(seq 90 120); do
        [ -e "/tmp/.X11-unix/X$display" ] && continue
        Xvfb ":$display" -noreset -screen 0 800x600x24 >/dev/null 2>&1 &
        XVFB_PID=$!
        export DISPLAY=":$display"
        break
    done
    for _ in $(seq 50); do xdpyinfo >/dev/null 2>&1 && break; sleep 0.1; done
fi
unset WAYLAND_DISPLAY

mkdir -p "$WORK/layers" "$WORK/data/vulkan/implicit_layer.d" "$WORK/home"
sed "s|\"library_path\": \"[^\"]*\"|\"library_path\": \"$BUILD_DIR/src/libvkpost.so\"|" "$BUILD_DIR/config/vkPost.json" \
    >"$WORK/data/vulkan/implicit_layer.d/vkPost.json"
printf '{"file_format_version": "1.1.2", "layer": {"name": "VK_LAYER_VKPOST_test_fault", "type": "GLOBAL", "library_path": "%s", "api_version": "1.3.0", "implementation_version": "1", "description": "lets calls fail", "functions": {"vkGetInstanceProcAddr": "vkPostTestFault_GetInstanceProcAddr", "vkGetDeviceProcAddr": "vkPostTestFault_GetDeviceProcAddr"}}}\n' \
    "$FAULT_LAYER" >"$WORK/layers/fault.json"
export XDG_DATA_HOME="$WORK/data" HOME="$WORK/home" XDG_CACHE_HOME="$WORK/cache" XDG_CONFIG_HOME="$WORK/config"
export VK_LAYER_PATH="$WORK/layers" VK_INSTANCE_LAYERS=VK_LAYER_VKPOST_test_fault ENABLE_VKPOST=1 VKPOST_LOG_LEVEL=info
unset VKPOST_CONFIG VKPOST_CRASH_GUARD VKPOST_TEST_FAULT VKPOST_TEST_ABORT

CUBE=(vkcube)
vkcube --help 2>&1 | grep -- '--wsi' >/dev/null && CUBE=(vkcube --wsi xcb)
export CUBE_COMMAND="${CUBE[*]}" WORK
# without the depth hooks, whose calls are the game's (see fault_test_layer.c)
PLAIN="depthCaptureLive=off;osd=off"

echo "== every call of vkPost fails once, all from there on, and crashes"
# one <same|all|crash> <n> <name>: says so if the game didn't make it
one() {
    local last="$2" kind=error guard=0 log="$WORK/fault-$3-$1-$2.log" cache="$WORK/cache-$3-$1-$2"
    [ "$1" = all ] && last=1000000
    [ "$1" = crash ] && { kind=crash; guard=1; }
    # shellcheck disable=SC2086 # a command and its arguments
    XDG_CACHE_HOME="$cache" VKPOST_CRASH_GUARD="$guard" VKPOST_TEST_FAULT="$kind" VKPOST_TEST_FAULT_AT="$2" VKPOST_TEST_FAULT_TO="$last" \
        timeout 60 $CUBE_COMMAND --c 6 >"$log" 2>&1
    local code=$? problem=""
    [ "$code" = 0 ] || problem="exit code $code "
    grep -aq 'AddressSanitizer\|runtime error' "$log" && problem+="sanitizer "
    if [ "$1" = crash ]; then
        grep -aq 'the game goes on without effects' "$log" || problem+="not told "
        grep -q '^it crashed: SIGSEGV (memory at 0x8) in libvkpost-test-fault-layer.so' "$cache/vkPost/crash/vkcube.log" 2>/dev/null || problem+="no crash log "
    fi
    rm -rf "$cache"
    if [ -z "$problem" ]; then rm -f "$log"; else echo "call $2: $problem($(grep -am1 'fault layer' "$log"), $log)"; fi
}
export -f one
printf 'LUT_3D_SIZE 2\n0 0 0\n1 0 0\n0 1 0\n1 1 0\n0 0 1\n1 0 1\n0 1 1\n1 1 1\n' >"$WORK/lut.cube"
sweep() {
    export VKPOST_CONFIG="$2;$PLAIN"
    local calls
    calls="$(VKPOST_CRASH_GUARD=0 VKPOST_TEST_FAULT=count timeout 60 "${CUBE[@]}" --c 6 2>&1 | grep -a 'calls of vkPost' | grep -oE '[0-9]+')"
    local problems=""
    [ "${calls:-0}" -gt 20 ] || problems="only ${calls:-0} calls counted; "
    local kinds="same all"
    [ "${FAULTS_ONLY:-0}" = 1 ] || kinds="same all crash"
    for kind in $kinds; do
        problems+="$(seq 1 "$EVERY" "${calls:-0}" | xargs -P "$(nproc)" -I{} bash -c "one $kind {} $1" 2>/dev/null | head -n 5 | tr '\n' ';')"
    done
    check "faults-$1 ($calls calls)" "$problems"
    unset VKPOST_CONFIG
}
sweep simple "effects=cas:color;colorSaturation=0"
sweep images "effects=smaa:lut:grain:dls;lutFile=$WORK/lut.cube"
sweep reshade "effects=taa:cmaa2"
sweep generated "effects=cas;frameGeneration=2"
sweep supersampling "effects=cas;supersampling=1.5"
# (textureLodBias: the textures stay as they are, so the samplers that the game makes don't come from vkPost)
sweep upscale "effects=cas;upscale=fsr;renderScale=0.5;textureLodBias=1"
sweep overlay "effects=cas;osd=on;osdOnLaunch=on;splitViewOnLaunch=on"

echo "== changing the config fails while the game runs"
problems=""
mkdir -p "$XDG_CONFIG_HOME/vkPost"
printf 'effects = cas\n%s\n' "${PLAIN//;/$'\n'}" >"$XDG_CONFIG_HOME/vkPost/vkPost.conf"
initial="$(VKPOST_CRASH_GUARD=0 VKPOST_TEST_FAULT=count timeout 60 "${CUBE[@]}" --c 30 2>&1 | grep -a 'calls of vkPost' | grep -oE '[0-9]+')"
VKPOST_CRASH_GUARD=0 VKPOST_TEST_FAULT=error VKPOST_TEST_FAULT_AT=$((initial + 1)) VKPOST_TEST_FAULT_TO=1000000 \
    VKPOST_CONFIG="fpsLimit=60" timeout 60 "${CUBE[@]}" --c 360 >"$WORK/reload.log" 2>&1 &
pid=$!
sleep 2
printf 'effects = smaa:color\ncolorSaturation = 0\n%s\n' "${PLAIN//;/$'\n'}" >"$XDG_CONFIG_HOME/vkPost/vkPost.conf"
wait "$pid" || problems+="exit code $?; "
grep -aq 'fault layer: call .* fails' "$WORK/reload.log" || problems+="nothing failed; "
check reload "$problems"
rm -f "$XDG_CONFIG_HOME/vkPost/vkPost.conf"

if [ "${FAULTS_ONLY:-0}" = 1 ]; then
    echo "$PASSED passed, $FAILED failed"
    [ "$FAILED" = 0 ]
    exit
fi

echo "== a driver that refuses what vkPost adds"
# picture <name>: "yes" if the window shows vkPost's effect (gray), "no" if it shows the game's colors, "nothing"
picture() {
    import -window root -crop 500x500+0+0 "$WORK/$1.png" 2>/dev/null
    convert "$WORK/$1.png" -colorspace HSL -format '%[fx:mean.g] %[fx:mean.b]' info: 2>/dev/null |
        awk '{ found = 1; print $2 < 0.01 ? "nothing" : $1 < 0.01 ? "yes" : "no" } END { if (!found) print "nothing" }'
}
GRAY="effects=color;colorSaturation=0;fpsLimit=60;$PLAIN"
# shown <name> [variables...]: runs vkcube for a while; $gray says what its window showed (picture), $code how it ended
shown() {
    local name="$1" pid ended=""
    shift
    # as long as it takes: without vkPost there is no frame rate limit
    env VKPOST_CONFIG="$GRAY" "$@" timeout 60 "${CUBE[@]}" --c 1000000 >"$WORK/$name.log" 2>&1 &
    pid=$!
    sleep 2.5
    gray="$(picture "$name")"
    kill -0 "$pid" 2>/dev/null || ended=1
    # it has shown more than 60 frames by now: that isn't a crash
    kill "$pid" 2>/dev/null
    wait "$pid"
    code=$?
    [ -z "$ended" ] && code=0
}
for refused in VK_KHR_swapchain_mutable_format VK_EXT_hdr_metadata; do
    problems=""
    shown "refused-$refused" VKPOST_CRASH_GUARD=0 VKPOST_TEST_REFUSE_EXTENSION="$refused"
    [ "$code" = 0 ] || problems+="exit code $code; "
    [ "$gray" = yes ] || problems+="no effects; "
    check "refused-$refused" "$problems"
done
problems=""
shown refused-swapchain VKPOST_CRASH_GUARD=0 VKPOST_TEST_REFUSE_SWAPCHAIN=1
[ "$code" = 0 ] || problems+="exit code $code; "
grep -aq 'the driver refused the swapchain' "$WORK/refused-swapchain.log" || problems+="not told; "
check refused-swapchain "$problems"

# no memory for the larger pictures: the game goes on at the window's size, with the effects
problems=""
shown no-memory VKPOST_CONFIG="$GRAY;supersampling=4" VKPOST_CRASH_GUARD=0 VKPOST_TEST_FAULT=error VKPOST_TEST_FAULT_AT=5 VKPOST_TEST_FAULT_CALL=vkCreateImage
[ "$code" = 0 ] || problems+="exit code $code; "
[ "$gray" = yes ] || problems+="no effects; "
grep -aq "couldn't be set up, maybe there isn't enough graphics memory" "$WORK/no-memory.log" || problems+="not told; "
check no-memory "$problems"

echo "== a crash while the game runs"
LOG="$XDG_CACHE_HOME/vkPost/crash/vkcube.log"
# the config changes, and building the new effects crashes: the window goes from vkPost's gray to the game's colors
problems=""
printf 'effects = color\ncolorSaturation = 0\nfpsLimit = 60\n%s\n' "${PLAIN//;/$'\n'}" >"$XDG_CONFIG_HOME/vkPost/vkPost.conf"
initial="$(VKPOST_TEST_FAULT=count timeout 60 "${CUBE[@]}" --c 30 2>&1 | grep -a 'calls of vkPost' | grep -oE '[0-9]+')"
VKPOST_TEST_FAULT=crash VKPOST_TEST_FAULT_AT=$((initial + 40)) timeout 60 "${CUBE[@]}" --c 1000000 >"$WORK/crash-later.log" 2>&1 &
pid=$!
sleep 2
[ "$(picture before)" = yes ] || problems+="no effects before; "
printf 'effects = smaa:color\ncolorSaturation = 0\n%s\n' "${PLAIN//;/$'\n'}" >"$XDG_CONFIG_HOME/vkPost/vkPost.conf"
sleep 2.5
grep -aq 'fault layer: crashing' "$WORK/crash-later.log" || problems+="nothing crashed; "
kill -0 "$pid" 2>/dev/null || problems+="the game is gone; "
[ "$(picture after)" = no ] || problems+="the window shows $(picture after); "
# the window changes its size: a new swapchain, without vkPost
if command -v xdotool >/dev/null; then
    xdotool search --name '^Vkcube' windowsize 300 300 >/dev/null 2>&1
    sleep 1
    kill -0 "$pid" 2>/dev/null || problems+="the game is gone after a resize; "
fi
kill "$pid" 2>/dev/null
wait "$pid" 2>/dev/null
for what in '^vkPost crash log of vkcube' 'failed in presenting a frame:' '^it crashed: SIGSEGV' '^It was setting up the effect ' '^Code on the stack' \
    'libvkpost.so+0x' '^GPU: ' '^swapchain: 500x500' '^window: X11' 'application: vkcube'; do
    grep -q "$what" "$LOG" 2>/dev/null || problems+="the crash log has no \"$what\"; "
done
check crash-later "$problems"
rm -f "$XDG_CONFIG_HOME/vkPost/vkPost.conf"

problems=""
shown aborts VKPOST_TEST_FAULT=crash VKPOST_TEST_FAULT_AT=20 VKPOST_TEST_ABORT=1
[ "$code$gray" = 0no ] || problems+="exit code $code, effects: $gray; "
grep -q '^it crashed: SIGABRT' "$LOG" || problems+="the crash log doesn't say so; "
check aborts "$problems"

# the thread's stack is used up: no room on it for the handler of the crash
problems=""
shown stack VKPOST_TEST_FAULT=crash VKPOST_TEST_FAULT_AT=20 VKPOST_TEST_STACK=1
[ "$code$gray" = 0no ] || problems+="exit code $code, effects: $gray; "
grep -q "^it crashed: SIG.*the thread's stack is used up" "$LOG" || problems+="the crash log doesn't say so; "
check stack "$problems"

# nothing stays behind: the next start has its effects
problems=""
shown next-start
[ "$code$gray" = 0yes ] || problems+="exit code $code, effects: $gray; "
check next-start "$problems"

# no crash, no log
problems=""
rm -rf "$XDG_CACHE_HOME/vkPost/crash"
shown no-crash
[ -e "$XDG_CACHE_HOME/vkPost/crash" ] && problems+="a crash log without a crash; "
check no-crash "$problems"

# the game's own crashes and signals are its own
problems=""
VKPOST_CONFIG="$GRAY" timeout 60 "${CUBE[@]}" --c 1000000 >"$WORK/own.log" 2>&1 &
pid=$!
sleep 1.5
pkill -SEGV -P "$pid" -x vkcube
wait "$pid" 2>/dev/null
code=$?
[ "$code" = 139 ] || [ "$code" = 124 ] || problems+="exit code $code; "
[ -e "$LOG" ] && problems+="a crash log of vkPost; "
check own-crash "$problems"

# turned off: a crash in vkPost ends the game as without all this
problems=""
VKPOST_CONFIG="$GRAY;crashGuard=off" VKPOST_TEST_FAULT=crash VKPOST_TEST_FAULT_AT=20 timeout 60 "${CUBE[@]}" --c 60 >"$WORK/turned-off.log" 2>&1
[ $? = 139 ] || problems+="it didn't crash; "
check turned-off "$problems"

# a cache folder that can't be written costs the log, nothing else
problems=""
rm -rf "$XDG_CACHE_HOME/vkPost"
touch "$XDG_CACHE_HOME/vkPost"
shown no-folder VKPOST_TEST_FAULT=crash VKPOST_TEST_FAULT_AT=20
[ "$code$gray" = 0no ] || problems+="exit code $code, effects: $gray; "
grep -aq 'the game goes on without effects' "$WORK/no-folder.log" || problems+="not told; "
check no-folder "$problems"
rm -f "$XDG_CACHE_HOME/vkPost"

if [ -x "$BUILD_DIR/tests/vkpost-gl-test-app" ] && [ -f "$BUILD_DIR/src/libvkpost-gl.so" ]; then
    echo "== OpenGL"
    problems=""
    # the last frame's colors: vkPost's gray without the crash, the program's own after it
    gl() { env -u ENABLE_VKPOST -u VK_INSTANCE_LAYERS LD_PRELOAD="$BUILD_DIR/src/libvkpost-gl.so" VKPOST_CONFIG="$GRAY;fpsLimit=0" "$@" "$BUILD_DIR/tests/vkpost-gl-test-app" --frames 60; }
    gl env >"$WORK/gl-plain.log" 2>&1 || problems+="exit code $? without a crash; "
    grep -q '^pixel top 84,84,84' "$WORK/gl-plain.log" || problems+="no effects ($(grep -m1 '^pixel top' "$WORK/gl-plain.log")); "
    gl env VKPOST_TEST_GL_CRASH_AT=20 >"$WORK/opengl.log" 2>&1 || problems+="exit code $?; "
    grep -q '^pixel top 204,51,51' "$WORK/opengl.log" || problems+="the window shows $(grep -m1 '^pixel top' "$WORK/opengl.log"); "
    grep -q '^state ok' "$WORK/opengl.log" || problems+="$(grep -m1 '^state' "$WORK/opengl.log"); "
    grep -q '^it crashed: SIGSEGV (memory at 0x8) in libvkpost-gl.so' "$XDG_CACHE_HOME/vkPost/crash/vkpost-gl-test-app.log" 2>/dev/null || problems+="no crash log; "
    check opengl "$problems"
fi

echo "== a crash while the settings menu is open"
# its keys and clicks were vkPost's: after the crash the game gets them again
if [ -f "$BUILD_DIR/src/vkpost" ] && command -v xdotool >/dev/null && command -v xev >/dev/null; then
    problems=""
    VKPOST_CONFIG="effects=cas;fpsLimit=60;$PLAIN" VKPOST_TEST_FAULT=crash VKPOST_TEST_FAULT_AT=1 VKPOST_TEST_FAULT_WHEN="$WORK/now" \
        timeout 60 "${CUBE[@]}" >"$WORK/menu.log" 2>&1 &
    pid=$!
    sleep 3
    window="$(xwininfo -root -children 2>/dev/null | awk '$1 ~ /^0x/ { print $1; exit }')"
    xdotool windowfocus "$window" mousemove 100 100
    sh "$BUILD_DIR/src/vkpost" menu on >/dev/null 2>&1 || problems+="menu on failed; "
    sleep 0.5
    xev -id "$window" >"$WORK/menu-events.log" 2>&1 &
    xev=$!
    sleep 0.5
    xdotool key Down click 1
    sleep 0.5
    grep -q '^KeyPress\|^ButtonPress' "$WORK/menu-events.log" && problems+="the game got the menu's keys or clicks; "
    touch "$WORK/now"
    sh "$BUILD_DIR/src/vkpost" set casSharpness=0.9 >/dev/null 2>&1
    sleep 1
    grep -aq 'the game goes on without effects' "$WORK/menu.log" || problems+="it didn't crash; "
    xdotool key Down click 1
    sleep 0.5
    grep -q '^KeyPress' "$WORK/menu-events.log" || problems+="after the crash the game gets no keys; "
    grep -q '^ButtonPress' "$WORK/menu-events.log" || problems+="after the crash the game gets no clicks; "
    kill -0 "$pid" 2>/dev/null || problems+="the program ended; "
    kill "$xev" "$pid" 2>/dev/null
    wait "$xev" "$pid" 2>/dev/null
    check menu "$problems"
else
    echo "SKIP  menu (needs the vkpost launcher, xdotool and xev)"
fi

# a game that renders larger or smaller than its window when vkPost crashes: it goes on, and when the window is resized the
# game's picture has the window's size (nobody is left who scales it)
if command -v xdotool >/dev/null && command -v import >/dev/null; then
    for scaled in "supersampling = 2" "upscale = fsr"; do
        name="resize-after-${scaled%% *}"
        problems=""
        printf 'effects = cas\nfpsLimit = 60\n%s\n%s\n' "$scaled" "${PLAIN//;/$'\n'}" >"$WORK/scaled.conf"
        rm -f "$WORK/now"
        VKPOST_CONFIG_FILE="$WORK/scaled.conf" VKPOST_TEST_FAULT=crash VKPOST_TEST_FAULT_AT=1 VKPOST_TEST_FAULT_WHEN="$WORK/now" \
            timeout 60 "${CUBE[@]}" --width 400 --height 300 >"$WORK/$name.log" 2>&1 &
        pid=$!
        sleep 2
        grep -aq "the game renders at" "$WORK/$name.log" || problems+="it isn't scaled; "
        touch "$WORK/now"
        printf 'effects = smaa\nfpsLimit = 60\n%s\n%s\n' "$scaled" "${PLAIN//;/$'\n'}" >"$WORK/scaled.conf"
        sleep 2
        grep -aq 'the game goes on without effects' "$WORK/$name.log" || problems+="it didn't crash; "
        window="$(xwininfo -root -children 2>/dev/null | awk '$1 ~ /^0x/ { print $1; exit }')"
        xdotool windowmove "$window" 0 0 windowsize "$window" 500 360
        sleep 1.5
        # vkcube's background in all four corners: the whole picture is there, and nothing but it
        import -window root "$WORK/$name.png" 2>/dev/null
        corners="$(for at in 2+2 497+2 2+357 497+357; do convert "$WORK/$name.png" -crop "1x1+$at" -format '%[fx:int(255*r)] ' info:; done)"
        [ "$corners" = "51 51 51 51 " ] || problems+="the corners of the window are $corners; "
        kill -0 "$pid" 2>/dev/null || problems+="the program ended; "
        kill "$pid" 2>/dev/null
        wait "$pid" 2>/dev/null
        check "$name" "$problems"
    done
fi

# No memory for a request of vkPost (tests/no_memory_library.cpp), at one place of its code after the other: the games must go on.
# (not with the sanitizers, which have their own memory)
NO_MEMORY="$BUILD_DIR/tests/libvkpost-test-no-memory.so"
# no_memory <name> <command ...>
no_memory() {
    local name="$1" problems="" places place tried=0
    shift
    VKPOST_TEST_NO_MEMORY=0 timeout 60 "$@" >"$WORK/$name.log" 2>&1 || problems="exit code $? with enough memory; "
    places="$(awk '/^places that ask for memory/ { print $NF }' "$WORK/$name.log")"
    [ "${places:-0}" -gt 100 ] || problems+="only ${places:-no} places found; "
    for place in $(seq $((RANDOM % (EVERY * 5) + 1)) $((EVERY * 5)) "${places:-0}"); do
        VKPOST_TEST_NO_MEMORY="$place" timeout 60 "$@" >"$WORK/$name-one.log" 2>&1
        code=$?
        tried=$((tried + 1))
        [ "$code" = 0 ] && continue
        problems+="place $place: exit code $code; "
        cat "$WORK/$name-one.log" >>"$WORK/$name.log"
    done
    check "$name ($tried of ${places:-0} places)" "$problems"
}
if [ "${FAULTS_ONLY:-0}" != 1 ] && [ -f "$NO_MEMORY" ]; then
    echo "== no memory"
    printf 'effects = cas:taa:deband\nosdOnLaunch = on\nshowTimings = on\n%s\n' "${PLAIN//;/$'\n'}" >"$WORK/memory.conf"
    export VKPOST_CONFIG_FILE="$WORK/memory.conf" VKPOST_LOG_LEVEL=warn
    no_memory no-memory-vulkan env -u VK_INSTANCE_LAYERS LD_PRELOAD="$NO_MEMORY" "${CUBE[@]}" --c 20
    if [ -x "$BUILD_DIR/tests/vkpost-gl-test-app" ] && [ -f "$BUILD_DIR/src/libvkpost-gl.so" ]; then
        no_memory no-memory-opengl env -u ENABLE_VKPOST -u VK_INSTANCE_LAYERS LD_PRELOAD="$NO_MEMORY:$BUILD_DIR/src/libvkpost-gl.so" \
            "$BUILD_DIR/tests/vkpost-gl-test-app" --frames 20 --resize-at 10
    fi
    if [ -x "$BUILD_DIR/tests/vkpost-gl-test-app" ] && [ -f "$BUILD_DIR/src/libvkpost-gl.so" ]; then
        # (a window as large as the screen that the game is told, upscaled, with frames between its own)
        printf 'effects = cas:hud:oled\nupscale = fsr\nrenderScale = 0.5\nframeGeneration = 3\nanisotropicFiltering = 8\n%s\n' "${PLAIN//;/$'\n'}" >"$WORK/memory.conf"
        SCREEN="$(xdpyinfo | awk '/dimensions:/ { split($2, size, "x"); print int(size[1] / 2) "x" int(size[2] / 2); exit }')"
        no_memory no-memory-upscaling env -u ENABLE_VKPOST -u VK_INSTANCE_LAYERS LD_PRELOAD="$NO_MEMORY:$BUILD_DIR/src/libvkpost-gl.so" \
            "$BUILD_DIR/tests/vkpost-gl-test-app" --frames 8 --size "$SCREEN"
    fi
    if [ -x "$BUILD_DIR/tests/vkpost-gl-random-windows-test" ] && [ -f "$BUILD_DIR/src/libvkpost-gl.so" ]; then
        # (1: the window isn't what the test expects, vkPost having turned itself off. The program went on)
        printf 'effects = cas\nsupersampling = 2\n' >"$WORK/memory.conf"
        no_memory no-memory-supersampling env -u ENABLE_VKPOST -u VK_INSTANCE_LAYERS SDL_VIDEODRIVER=x11 LD_PRELOAD="$NO_MEMORY:$BUILD_DIR/src/libvkpost-gl.so" \
            sh -c '"$0" 3 3 2 || [ $? = 1 ]' "$BUILD_DIR/tests/vkpost-gl-random-windows-test"
    fi
fi

echo "$PASSED passed, $FAILED failed"
[ "$FAILED" = 0 ]
