#!/usr/bin/env bash
# The settings menu in native Wayland windows: while it is open, its keys and the mouse don't reach the program, other keys
# do, and afterwards everything does (src/wayland_hold.hpp). Runs programs that print the input they get under a headless
# sway (tests/wayland/input_test.c with Vulkan, tests/gl/gl_sdl_test.c with SDL and OpenGL), with a keyboard and a mouse of
# its own (tests/wayland/send_input.c). tests/run-proton-wayland-tests.sh does it in Proton's Wayland mode.
#
#   tests/run-wayland-menu-tests.sh <build folder>      (a build with -Dtests=true)
#
# Needs sway 1.9 or newer, grim, ImageMagick, a Vulkan driver (lavapipe) and the Vulkan validation layer.
# SANITIZER_PRELOAD: the sanitizers' libraries for a build with them, as for tests/run-gl-tests.sh.
set -uo pipefail
export VKPOST_CRASH_GUARD=0

BUILD_DIR="$(realpath "${1:?usage: $0 <build folder>}")"
SRC_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
VULKAN_APP="$BUILD_DIR/tests/vkpost-wayland-input-test"
SDL_APP="$BUILD_DIR/tests/vkpost-gl-sdl-test"
for needed in "$VULKAN_APP" "$BUILD_DIR/tests/vkpost-wayland-send-input"; do
    [ -x "$needed" ] || { echo "$needed is missing: it needs -Dtests=true, wayland-protocols, wayland-scanner and libxkbcommon"; exit 1; }
done
for needed in sway grim convert; do
    command -v "$needed" >/dev/null || { echo "$needed is missing"; exit 1; }
done

WORK="$(mktemp -d /tmp/vkpost-wayland-menu-XXXXXX)"
PASSED=0
FAILED=0
APP_PID="" SWAY_PID="" INPUT_PID=""
stop_compositor() {
    exec 9>&-
    for pid in $APP_PID $INPUT_PID $SWAY_PID; do kill "$pid" 2>/dev/null; done
    wait 2>/dev/null
    APP_PID="" SWAY_PID="" INPUT_PID=""
}
cleanup() {
    stop_compositor
    if [ "$FAILED" = 0 ]; then rm -rf "$WORK"; else echo "logs and pictures are in $WORK (kept)"; fi
}
trap cleanup EXIT
unset DISPLAY WAYLAND_DISPLAY WAYLAND_SOCKET ENABLE_VKPOST DISABLE_VKPOST

# the layer of the build, and a copy of it with another name: two vkPosts in one process, as the layer and the OpenGL
# library can be
mkdir -p "$WORK/data/vulkan/implicit_layer.d" "$WORK/two/vulkan/implicit_layer.d"
sed "s|\"library_path\": \"[^\"]*\"|\"library_path\": \"$BUILD_DIR/src/libvkpost.so\"|" "$BUILD_DIR/config/vkPost.json" \
    >"$WORK/data/vulkan/implicit_layer.d/vkPost.json"
cp "$WORK/data/vulkan/implicit_layer.d/vkPost.json" "$WORK/two/vulkan/implicit_layer.d/"
cp "$BUILD_DIR/src/libvkpost.so" "$WORK/libsecond.so"
sed "s|\"library_path\": \"[^\"]*\"|\"library_path\": \"$WORK/libsecond.so\"|;s|VK_LAYER_VKPOST_post_processing|VK_LAYER_VKPOST_second|" \
    "$BUILD_DIR/config/vkPost.json" >"$WORK/two/vulkan/implicit_layer.d/second.json"

# compositor <size> <scale> [<line of its config>]: a sway with one screen of that many pixels, and the keyboard and the mouse
compositor() {
    stop_compositor
    export XDG_RUNTIME_DIR="$WORK/runtime"
    unset WAYLAND_DISPLAY
    rm -rf "$XDG_RUNTIME_DIR" "$WORK/input" "$WORK/input-done"
    mkdir -m 700 "$XDG_RUNTIME_DIR"
    printf 'output HEADLESS-1 mode --custom %s@60Hz scale %s\nseat * pointer_constraint enable\ndefault_border none\nxwayland disable\n%s\n' "$1" "$2" "${3:-}" >"$WORK/sway.conf"
    WLR_BACKENDS=headless WLR_LIBINPUT_NO_DEVICES=1 WLR_RENDERER=pixman sway -c "$WORK/sway.conf" >"$WORK/sway.log" 2>&1 &
    SWAY_PID=$!
    for _ in $(seq 100); do
        WAYLAND_DISPLAY="$(find "$XDG_RUNTIME_DIR" -name 'wayland-[0-9]' -printf '%f' -quit)"
        [ -n "$WAYLAND_DISPLAY" ] && break
        sleep 0.1
    done
    [ -n "$WAYLAND_DISPLAY" ] || { echo "sway did not start:"; tail -n 20 "$WORK/sway.log"; exit 1; }
    export WAYLAND_DISPLAY
    mkfifo "$WORK/input"
    "$BUILD_DIR/tests/vkpost-wayland-send-input" <"$WORK/input" >"$WORK/input-done" 2>"$WORK/send-input.log" &
    INPUT_PID=$!
    exec 9>"$WORK/input"
    # until they are there: programs ask for the keyboard when they start
    problems=""
    send
    [ -z "$problems" ] || { echo "no keyboard and mouse:"; cat "$WORK/send-input.log"; exit 1; }
}

# start <name> <config> <command...>: the program with vkPost, until it has drawn 10 frames
start() {
    name="$1" problems="" SEEN=0
    : >"$WORK/$name.log"
    local config="$2"
    shift 2
    rm -rf "$WORK/cache"
    XDG_DATA_HOME="${DATA:-$WORK/data}" XDG_CACHE_HOME="$WORK/cache" VKPOST_LOG_LEVEL=info VKPOST_CONFIG_FILE=/dev/null \
        VKPOST_CONFIG="effects=cas;menuKey=End;$config" "$@" >"$WORK/$name.log" 2>&1 &
    APP_PID=$!
    for _ in $(seq 600); do
        grep -q '10 frames drawn' "$WORK/$name.log" && return 0
        kill -0 "$APP_PID" 2>/dev/null || break
        sleep 0.1
    done
    problems+="no frames drawn; "
    return 1
}
vulkan() { ENABLE_VKPOST=1 VK_INSTANCE_LAYERS="${LAYERS-VK_LAYER_KHRONOS_validation}" exec "$VULKAN_APP" "$@"; }
export -f vulkan
export VULKAN_APP

# send <command>...: waits until they were all sent (see tests/wayland/send_input.c)
send() {
    local before
    before="$(wc -l <"$WORK/input-done")"
    printf '%s\n' "$@" "sleep 150" done >&9
    for _ in $(seq 300); do
        [ "$(wc -l <"$WORK/input-done")" -gt "$before" ] && return
        sleep 0.1
    done
    problems+="the input wasn't sent; "
}
# what the program printed about its input since the last call (a number of movements in a row is one)
got() {
    sleep "${WAIT:-0.3}"
    printed_now
}
printed_now() {
    local lines
    lines="$(grep -E "^(key|button|wheel|motion|relative)" "$WORK/$name.log")"
    printed="$(tail -n "+$((SEEN + 1))" <<<"$lines" | sed -E 's/^(motion|relative) .*/\1/;s/^wheel.*/wheel/' | uniq | paste -sd, -)"
    NEXT="$(grep -c . <<<"$lines")"
}
# printed_times <line> <times>: waits until the program has printed a line that many times
printed_times() {
    for _ in $(seq 100); do
        [ "$(grep -c "^$1" "$WORK/$name.log")" -ge "$2" ] && return
        sleep 0.1
    done
    problems+="it didn't print \"$1\" $2 times; "
    where_is_it
}
# where the program is, if it stands still
where_is_it() {
    local before
    before="$(wc -c <"$WORK/$name.log")"
    echo "---- $name (process $APP_PID, $(ps -o stat=,time= -p "$APP_PID")):"
    if command -v gdb >/dev/null; then
        timeout 60 gdb -p "$APP_PID" -batch -ex "thread apply all bt 24" 2>/dev/null | grep -E '^(Thread|#)' | cut -c1-160 | head -n 60
    else
        for thread in /proc/"$APP_PID"/task/*; do echo "$(cat "$thread/comm" "$thread/wchan" "$thread/syscall" 2>/dev/null | tr '\n' ' ')"; done
    fi
    sleep 2
    echo "---- it printed $(($(wc -c <"$WORK/$name.log") - before)) bytes in 2 more seconds"
}
# expect <expected> <when>: within 10 seconds (a machine may stand still for a moment), and nothing more after it
expect() {
    got
    for _ in $(seq 50); do
        [ "$printed" = "$1" ] && break
        sleep 0.2
        printed_now
    done
    if [ "$printed" = "$1" ]; then
        sleep 0.2
        printed_now
    fi
    SEEN="$NEXT"
    [ "$printed" = "$1" ] && return
    problems+="$2: the program got \"$printed\" instead of \"$1\"; "
    where_is_it
}
# menu <opened|closed>: presses its key and waits until it is
menu() {
    local before
    before="$(grep -c "settings menu $1" "$WORK/$name.log")"
    send "key 107"
    for _ in $(seq 100); do
        [ "$(grep -c "settings menu $1" "$WORK/$name.log")" -gt "$before" ] && return
        sleep 0.1
    done
    problems+="the menu wasn't $1; "
    where_is_it
}
finish() {
    if [ -n "$APP_PID" ]; then
        kill -0 "$APP_PID" 2>/dev/null || problems+="the program ended; "
        kill "$APP_PID" 2>/dev/null
        wait "$APP_PID" 2>/dev/null
        APP_PID=""
    fi
    report
}
report() {
    grep -qE '^wrong|another surface|the connection is broken' "$WORK/$name.log" && problems+="$(grep -m1 -E '^wrong|another surface|the connection is broken' "$WORK/$name.log"); "
    grep -q 'vkPost err' "$WORK/$name.log" && problems+="$(grep -m1 'vkPost err' "$WORK/$name.log"); "
    grep -qE 'VUID-|AddressSanitizer|runtime error' "$WORK/$name.log" && problems+="$(grep -m1 -E 'VUID-|AddressSanitizer|runtime error' "$WORK/$name.log" | cut -c1-300); "
    if [ -z "$problems" ]; then
        echo "PASS  $name"
        PASSED=$((PASSED + 1))
    else
        echo "FAIL  $name: $problems"
        FAILED=$((FAILED + 1))
        tail -n 15 "$WORK/$name.log" | sed 's/^/    /'
    fi
}

# the color of the picture at x,y: with the compositor's pointer (shot -c) or without
shot() { grim ${2:-} "$WORK/$name-$1.png" 2>/dev/null; }
color_at() { convert "$WORK/$name-$1.png" -crop "1x1+$2+$3" +repage -depth 8 -format '%[fx:int(255*r+.5)],%[fx:int(255*g+.5)],%[fx:int(255*b+.5)]' info: 2>/dev/null; }

KEY="key 103 down,key 103 up" CLICK="button 272 down,button 272 up" OPENS="key 107 down,key 107 up" OTHER="key 30 down,key 30 up"
[ -x "$SDL_APP" ] && SDL=1 || { SDL=0; echo "SKIP  the SDL programs (no $SDL_APP)"; }

# round <movement>: without the menu, with it, after it. movement: what the program calls the mouse's movements
round() {
    send "at 300 300 640 480" "sleep 300"
    got; SEEN="$NEXT"
    send "key 103" "click" "wheel 1" "move 4 4"
    expect "$KEY,$CLICK,wheel,$1" "without the menu"
    menu opened
    send "sleep 200" "key 103" "key 108" "click" "click 273" "wheel 1" "move 5 6" "key 30"
    expect "$OPENS,$OTHER" "with the menu (only the key that opens it and another key)"
    # a key and a button that are let go of only after the menu is closed: the program doesn't know that they were down
    send "down 108" "button 272 1"
    menu closed
    send "sleep 100" "up 108" "button 272 0"
    expect "" "closing the menu"
    send "key 103" "click" "wheel 1" "move 4 4"
    expect "$KEY,$CLICK,wheel,$1" "after the menu"
    # one that was down before is let go of for the program, too, while the menu is open
    send "down 103" "button 272 1"
    menu opened
    send "sleep 100" "up 103" "button 272 0" "sleep 100"
    menu closed
    expect "key 103 down,button 272 down,$OPENS,key 103 up,button 272 up" "a key and a button held while the menu opens"
}

compositor 640x480 1
# keys by the names people use: a capital letter, one of the number pad (1 is there with Num Lock only, and the End of the
# number pad isn't the menu's key), a combination, and F9 alone, which isn't pressed when Ctrl+F9 is
echo "== names of keys"
# says <text> <times> <when>: how often vkPost has said that
says() {
    for _ in $(seq 30); do
        [ "$(grep -c "$1" "$WORK/$name.log")" -ge "$2" ] && break
        sleep 0.1
    done
    [ "$(grep -c "$1" "$WORK/$name.log")" = "$2" ] || problems+="$3: \"$1\" $(grep -c "$1" "$WORK/$name.log") times, not $2; "
}
if start key-names "toggleKey=G;splitKey=KP_1;timingsKey=ctrl+f9;presetKey=F9;menuKey=PageUp" vulkan; then
    send "key 34"
    says "effects off" 1 "toggleKey = G"
    send "down 42" "key 34" "up 42"
    says "effects on" 1 "toggleKey = G, with Shift"
    send "key 79"
    says "before/after view on" 1 "splitKey = KP_1"
    send "down 29" "key 67" "up 29"
    says "GPU times on" 1 "timingsKey = ctrl+f9"
    says "no presets" 0 "presetKey = F9 with Ctrl+F9"
    send "key 67"
    says "vkPost err:   no presets\|no presets: add" 1 "presetKey = F9"
    send "key 104"
    says "settings menu opened" 1 "menuKey = PageUp"
fi
# (that there are no presets is no error of vkPost's here)
sed -i 's/vkPost err:   no presets/no presets/' "$WORK/$name.log"
finish

echo "== a lower frame rate while another window has the focus"
# the next window takes the focus, and gives it back when it is closed
for kind in vulkan opengl; do
    [ "$kind" = opengl ] && [ "$SDL" = 0 ] && continue
    if [ "$kind" = vulkan ]; then run=(vulkan); else run=(env SDL_VIDEODRIVER=wayland LD_PRELOAD="${SANITIZER_PRELOAD:+$SANITIZER_PRELOAD:}$BUILD_DIR/src/libvkpost-gl.so" "$SDL_APP" --input); fi
    if start "background-$kind" "fpsLimitBackground=5" "${run[@]}"; then
        sleep 1
        says "in the background" 0 "before another window is there"
        "$VULKAN_APP" >"$WORK/other.log" 2>&1 &
        OTHER_PID=$!
        says "in the background" 1 "with another window"
        kill "$OTHER_PID"
        wait "$OTHER_PID" 2>/dev/null
        says "in the foreground" 1 "without the other window"
    fi
    finish
done

echo "== Vulkan programs in a native Wayland window: a table of functions for each object, or one function for all events"
for dispatcher in 0 1; do
    kind="$([ "$dispatcher" = 1 ] && echo dispatcher || echo table)"
    if start "$kind" "" bash -c "vulkan --dispatcher $dispatcher"; then
        round motion
        # the program sets its pointer image again when the mouse comes back to it after the menu, once
        printed="$(sed -n '/settings menu closed/,/settings menu opened/p' "$WORK/$name.log" | grep -E '^(enter|leave|cursor)' | sed 's/ .*//' | paste -sd, -)"
        [ "$printed" = "leave,enter,cursor" ] || problems+="after the menu the program saw \"$printed\" of its pointer image; "
    fi
    finish

    if start "$kind-locked" "" bash -c "vulkan --lock 1 --hide 1 --dispatcher $dispatcher"; then
        round relative
        # the mouse works in the menu, with a pointer that vkPost draws: from a quarter of the picture to an empty place
        menu opened
        send "sleep 200" "move 400 280" "sleep 300"
        shot locked
        [ "$(color_at locked 562 406)" = "247,236,237" ] || problems+="no pointer where the mouse is ($(color_at locked 562 406)); "
        [ "$(color_at locked 540 406)" = "$(color_at locked 600 20)" ] || problems+="something else is drawn there; "
        menu closed
    fi
    finish

    if start "$kind-late" "" bash -c "vulkan --late 60 --dispatcher $dispatcher"; then
        # it reads its events only every second: vkPost has opened and closed the menu long before
        WAIT=2
        got; SEEN="$NEXT"
        send "key 103" "key 107" "sleep 150" "key 108" "click" "key 107" "sleep 100" "key 103"
        expect "$KEY,$OPENS,$KEY" "all at once"
        WAIT=0.3
    fi
    finish

    if start "$kind-slow" "fpsLimit=4" bash -c "vulkan --late 50 --dispatcher $dispatcher"; then
        # four frames a second: vkPost gets the menu's key and what was pressed before and after it at once. The program reads
        # its events with the 50th frame
        sleep 0.5
        send "key 103" "key 107" "key 108" "sleep 700" "key 108" "key 30" "key 107" "key 103"
        WAIT=11
        expect "$KEY,$OPENS,$OTHER,$KEY" "in slow frames"
        WAIT=0.3
    fi
    finish

    if start "$kind-new-objects" "" bash -c "vulkan --again 4 --lock 1 --dispatcher $dispatcher"; then
        send "at 300 300 640 480"
        menu opened
        got; SEEN="$NEXT"
        for _ in $(seq 100); do grep -q 'new objects' "$WORK/$name.log" && break; sleep 0.1; done
        grep -q 'new objects' "$WORK/$name.log" || problems+="it has no new objects; "
        sleep 0.5
        got; SEEN="$NEXT"
        send "key 103" "click" "wheel 1" "move 5 5" "key 30"
        expect "$OTHER" "with a new keyboard and mouse"
        menu closed
        send "key 103" "click" "move 5 5"
        expect "$KEY,$CLICK,relative" "after the menu"
    fi
    finish

    # the program ends Vulkan and closes its connection to the compositor while the menu is open, and starts again with new ones
    if start "$kind-new-connection" "" bash -c "vulkan --lock 1 --dispatcher $dispatcher"; then
        send "at 300 300 640 480"
        for again in 1 2; do
            [ "$again" = 1 ] && menu opened
            got; SEEN="$NEXT"
            kill -USR2 "$APP_PID"
            printed_times "without Vulkan" "$again"
            send "key 103" "click"
            expect "$KEY,$CLICK" "without a window that shows the menu ($again)"
            printed_times "10 frames drawn" $((again + 1))
            # the menu is still open
            send "at 300 300 640 480" "sleep 200"
            got; SEEN="$NEXT"
            send "key 103" "click" "move 4 4" "key 30"
            expect "$OTHER" "with the menu in the new window ($again)"
        done
        menu closed
        send "key 103" "click" "move 4 4"
        expect "$KEY,$CLICK,relative" "after the menu"
    fi
    finish

    if DATA="$WORK/two" start "$kind-two" "" bash -c "vulkan --dispatcher $dispatcher"; then
        round motion
        [ "$(grep -c 'settings menu opened' "$WORK/$name.log")" = 4 ] || problems+="not both of them opened their menus; "
        # (they look for new objects all the time while the menu is open)
        menu opened
        send "sleep 1500" "key 103"
        menu closed
        expect "$OPENS" "a longer time"
    fi
    finish

    start "$kind-ends" "" bash -c "vulkan --seconds 4 --lock 1 --dispatcher $dispatcher" && send "at 300 300 640 480" "key 107" "key 103" "move 4 4"
    wait "$APP_PID" || problems+="exit code $?; "
    APP_PID=""
    grep -q '^done' "$WORK/$name.log" || problems+="it didn't end in order; "
    report

    # new objects all the time in another thread, while the menu opens and closes and vkPost looks for them
    if start "$kind-churn" "" bash -c "vulkan --seconds 14 --churn 1 --lock 1 --dispatcher $dispatcher"; then
        send "at 300 300 640 480"
        for _ in $(seq 12); do
            printf '%s\n' "key 107" "move 3 3" "click" "key 103" "wheel 1" "sleep 120" "key 107" "move -3 -3" "click" "key 103" "sleep 50" >&9
        done
    fi
    wait "$APP_PID" || problems+="exit code $?; "
    APP_PID=""
    send
    [ "$(sed -n 's/ times new objects$//p' "$WORK/$name.log")" -gt 100 ] 2>/dev/null || problems+="not enough new objects; "
    # (with the sanitizers it draws a few frames a second and misses most of the presses)
    [ "$(grep -c 'settings menu closed' "$WORK/$name.log")" -ge "$([ -n "${SANITIZER_PRELOAD:-}" ] && echo 1 || echo 5)" ] || problems+="the menu wasn't opened and closed; "
    grep -q '^done' "$WORK/$name.log" || problems+="it didn't end in order; "
    report
done

echo "== the pointer over the menu"
if start hidden-pointer "" bash -c "vulkan --hide 1"; then
    send "at 560 400 640 480" "sleep 300"
    shot before -c
    menu opened
    send "sleep 500"
    shot during -c
    [ "$(color_at before 562 406)" = "$(color_at before 600 20)" ] || problems+="the program doesn't hide the pointer; "
    [ "$(color_at during 562 406)" != "$(color_at during 600 20)" ] || problems+="no pointer with the menu; "
    menu closed
    send "move -200 0" "sleep 300"
    shot after -c
    [ "$(color_at after 362 406)" = "$(color_at after 600 20)" ] || problems+="the pointer stays after the menu; "
fi
finish

echo "== clicks on a row, on screens with a scale"
# clicks <name> <pixels> <scale> <program's scale> <units> <x> <y> [<commands>...]: two clicks on the row of fpsLimit
# (the first selects it, the second changes it) at x,y of a screen of units
clicks() {
    local label="$1" pixels="$2" scale="$3" own="$4" units="$5" x="$6" y="$7"
    shift 7
    # (the windows at 40,30)
    compositor "$pixels" "$scale" "$([[ "$label" = *-window ]] && echo 'for_window [title="input test"] floating enable, move absolute position 40 30')"
    if start "$label" "" bash -c "vulkan --scale $own"; then
        send "$@" "at $x $y $units" "sleep 300"
        menu opened
        send "sleep 300" "click" "sleep 100" "click" "sleep 300"
        got; SEEN="$NEXT"
        for _ in $(seq 30); do
            changed="$(sed -n 's/^changed=//p' "$WORK"/cache/vkPost/control/*/state 2>/dev/null)"
            [ -n "$changed" ] && break
            sleep 0.1
        done
        [ "$changed" = fpsLimit ] || problems+="the clicks changed \"$changed\" instead of fpsLimit; "
    fi
    finish
}
clicks scale-1 640x480 1 1 "640 480" 60 95
clicks scale-2-fullscreen 640x480 2 2 "320 240" 30 47
clicks scale-2-window 1280x960 2 2 "640 480" 70 77
# (a program that doesn't know about the scale: the mouse has been where a window with it doesn't reach)
clicks scale-2-unaware 1280x960 2 1 "640 480" 60 95 "at 600 440 640 480" "sleep 100"
clicks scale-1.5-window 1200x900 1.5 1 "800 600" 80 93

compositor 640x480 1
echo "== options, an unknown libwayland, a crash"
if start menu-blocks-game-off "menuBlocksGame=off" bash -c "vulkan"; then
    send "at 300 300 640 480"
    menu opened
    got; SEEN="$NEXT"
    send "key 103" "click" "wheel 1" "move 4 4"
    expect "$KEY,$CLICK,wheel,motion" "with menuBlocksGame = off"
fi
finish
if start unknown-libwayland "" env VKPOST_TEST_NO_WAYLAND_HOLD=1 bash -c "vulkan"; then
    send "at 300 300 640 480"
    menu opened
    got; SEEN="$NEXT"
    send "key 103" "click"
    expect "$KEY,$CLICK" "when it can't be done"
    [ "$(grep -c "the settings menu's keys and clicks reach the game too" "$WORK/$name.log")" = 1 ] || problems+="no message, or more than one; "
fi
finish

# vkPost crashes while the menu is open (tests/fault_test_layer.c, below vkPost): the program gets its input again
mkdir -p "$WORK/layers"
printf '{"file_format_version": "1.1.2", "layer": {"name": "VK_LAYER_VKPOST_test_fault", "type": "GLOBAL", "library_path": "%s", "api_version": "1.3.0", "implementation_version": "1", "description": "lets calls fail", "functions": {"vkGetInstanceProcAddr": "vkPostTestFault_GetInstanceProcAddr", "vkGetDeviceProcAddr": "vkPostTestFault_GetDeviceProcAddr"}}}\n' \
    "$BUILD_DIR/tests/libvkpost-test-fault-layer.so" >"$WORK/layers/fault.json"
# (the sanitizers catch the signals of the crash themselves)
if [ -n "${SANITIZER_PRELOAD:-}" ]; then
    echo "SKIP  crash (a build with sanitizers)"
elif start crash "depthCaptureLive=off;osd=off" env VKPOST_CRASH_GUARD=1 LAYERS=VK_LAYER_VKPOST_test_fault VK_LAYER_PATH="$WORK/layers" \
    VKPOST_TEST_FAULT=crash VKPOST_TEST_FAULT_AT=1 VKPOST_TEST_FAULT_WHEN="$WORK/now" bash -c "vulkan"; then
    send "at 300 300 640 480"
    menu opened
    got; SEEN="$NEXT"
    send "key 103" "click"
    expect "" "with the menu"
    touch "$WORK/now" # the next call that vkPost makes, for the menu's text
    sleep 1
    grep -q 'the game goes on without effects' "$WORK/crash.log" || problems+="it didn't crash; "
    send "key 103" "click" "move 4 4"
    expect "$KEY,$CLICK,motion" "after the crash"
    sed -i '/^vkPost err/d' "$WORK/crash.log" # what was meant to happen
    finish
else
    finish
fi

echo "== the end of the program (src/program_end.cpp)"
# exit() in one thread while another one is drawing, and Vulkan objects that are destroyed after main(), as in the
# destructor of a global object. Without the validation layer, whose own data is gone then
bad=0
for n in $(seq "${EXITS:-30}"); do
    start exit "fpsLimit=0" env LAYERS= bash -c "vulkan --exit 0.$((n % 4))$((RANDOM % 9 + 1))" || break
    for _ in $(seq 100); do kill -0 "$APP_PID" 2>/dev/null || break; sleep 0.1; done
    kill -0 "$APP_PID" 2>/dev/null && { where_is_it; kill -9 "$APP_PID"; }
    wait "$APP_PID" 2>/dev/null || bad=$((bad + 1))
    APP_PID=""
    [ -z "$(ls "$WORK/cache/vkPost/control" 2>/dev/null)" ] || { problems+="the folder of its commands is still there; "; break; }
done
# (one may be the driver's own: its threads are still at work then)
[ "$bad" -le 1 ] || problems+="$bad of ${EXITS:-30} crashed or didn't end; "
report
# a child that the program forks ends while the menu is open: the program goes on as before
ended=""
for try in $(seq "${CHILDREN:-8}"); do
    start child "" env LAYERS= bash -c "vulkan" || break
    send "at 300 300 640 480"
    menu opened
    got; SEEN="$NEXT"
    kill -USR1 "$APP_PID"
    for _ in $(seq 100); do
        ended="$(sed -n 's/^child ended: //p' "$WORK/$name.log")"
        [ -n "$ended" ] && break
        sleep 0.1
    done
    [ "$ended" = 0 ] && break
    # (lavapipe's own end waits forever or crashes in many children, also without vkPost: it is before vkPost's)
    kill "$APP_PID"
    wait "$APP_PID" 2>/dev/null
    APP_PID=""
done
if [ -z "$problems" ] && [ "$ended" != 0 ]; then
    echo "SKIP  child (the driver doesn't let one end)"
else
    [ -n "$(ls "$WORK/cache/vkPost/control" 2>/dev/null)" ] || problems+="the folder of its commands is gone; "
    send "key 103" "click" "wheel 1" "move 4 4"
    expect "" "with the menu, after a child has ended"
    menu closed
    send "key 103" "click" "move 4 4"
    expect "$KEY,$CLICK,motion" "after the menu"
    finish
fi
start global-objects "screenshotAtFrame=12;screenshotDir=$WORK/shots" env LAYERS= bash -c "vulkan --global 1 --seconds 0.5"
wait "$APP_PID" || problems+="exit code $?; "
APP_PID=""
grep -q '^destroyed at the end' "$WORK/$name.log" || problems+="it didn't destroy its objects; "
[ -n "$(ls "$WORK/shots" 2>/dev/null)" ] || problems+="its last screenshot isn't there; "
report

if [ "$SDL" = 1 ]; then
    echo "== SDL with OpenGL"
    KEY="key Up down,key Up up" CLICK="button 1 down,button 1 up" OPENS="key End down,key End up" OTHER="key A down,key A up"
    sdl() {
        start "$1" "" env SDL_VIDEODRIVER=wayland LD_PRELOAD="${SANITIZER_PRELOAD:+$SANITIZER_PRELOAD:}$BUILD_DIR/src/libvkpost-gl.so" \
            "$SDL_APP" --frames 1000000 --wait-ms 15 --input "$2"
    }
    for mode in 1 2; do
        if sdl "$([ "$mode" = 1 ] && echo sdl || echo sdl-relative)" "$mode"; then
            send "at 300 300 640 480" "sleep 300"
            got; SEEN="$NEXT"
            send "key 103" "click" "wheel 1" "move 4 4"
            movement="$([ "$mode" = 1 ] && echo motion || echo relative)"
            expect "$KEY,$CLICK,wheel,$movement" "without the menu"
            menu opened
            send "sleep 200" "key 103" "key 108" "click" "wheel 1" "move 5 6" "key 30"
            expect "$OPENS,$OTHER" "with the menu"
            send "down 108" "button 272 1"
            menu closed
            send "sleep 100" "up 108" "button 272 0"
            expect "" "closing the menu"
            send "key 103" "wheel 1" "move 4 4"
            expect "$KEY,wheel,$movement" "after the menu"
        fi
        finish
    done

    # SDL's video, and its connection to the compositor with it, ends and starts again while the menu is open, twice
    rm -f "$WORK/next"
    if start sdl-new-connection "" env SDL_VIDEODRIVER=wayland LD_PRELOAD="${SANITIZER_PRELOAD:+$SANITIZER_PRELOAD:}$BUILD_DIR/src/libvkpost-gl.so" \
        "$SDL_APP" --frames 1000000 --wait-ms 15 --input 1 --again 2 --stop-file "$WORK/next"; then
        send "at 300 300 640 480"
        menu opened
        for again in 1 2; do
            touch "$WORK/next"
            printed_times "10 frames drawn" $((again + 1))
            send "at 300 300 640 480" "sleep 200"
            got; SEEN="$NEXT"
            send "key 103" "click" "move 4 4" "key 30"
            expect "$OTHER" "with the menu in the new window ($again)"
        done
        menu closed
        send "key 103" "move 4 4" "click"
        expect "$KEY,motion,$CLICK" "after the menu"
        [ "$(grep -c 'using Wayland key input' "$WORK/$name.log")" = 3 ] || problems+="vkPost didn't listen on each connection; "
    fi
    finish
fi

echo "$PASSED passed, $FAILED failed"
[ "$FAILED" = 0 ]
