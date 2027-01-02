#!/usr/bin/env bash
# Runs small Direct3D 9, 11 and 12 programs (tests/windows/dxtest.c) in GE-Proton's native Wayland mode
# (PROTON_ENABLE_WAYLAND=1) under a headless sway, and checks what the screen shows: without vkPost, with the layer, with
# adaptive frame generation (which asks for the screen's refresh rate), and a screenshot into the clipboard. Wine's Wayland
# driver shares its connection to the compositor with vkPost, see issue #73.
# And crashes in vkPost (src/crash_guard.hpp): the game goes on, while another thread of it has Windows exceptions all the
# time, which Wine makes from the same signals.
# And the settings menu's keys and the mouse, which the game doesn't get while the menu is open (src/wayland_hold.hpp).
# And supersampling, whose larger resolution is in the program's list of resolutions, here and with Wine's X11 driver (that
# part needs Xvfb and ImageMagick's import), in fullscreen, borderless and in windows, with Direct3D and OpenGL.
#
#   PROTON_DIR=<unpacked GE-Proton release> tests/run-proton-wayland-tests.sh <build folder> [<32-bit build folder>]
#
# Needs sway 1.10 or newer, wtype, grim, wl-clipboard, python3 with PIL, x86_64-w64-mingw32-gcc (and i686-w64-mingw32-gcc
# with a 32-bit build), gcc (with -m32), the headers of libwayland-client and libxkbcommon, lavapipe and the libraries GE-Proton takes from the Steam Runtime (FreeType, GnuTLS, libunwind).
set -uo pipefail
# a crash in vkPost ends the program here, instead of being caught (tests/run-crash-tests.sh tests that)
export VKPOST_CRASH_GUARD=0

USAGE="usage: PROTON_DIR=... $0 <build folder> [<32-bit build folder>]"
BUILD_DIR="$(realpath "${1:?$USAGE}")"
BUILD32_DIR="${2:+$(realpath "$2")}"
SRC="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
PROTON="$(realpath "${PROTON_DIR:?set PROTON_DIR to an unpacked GE-Proton release}")/files"
[ -x "$PROTON/bin/wine" ] || { echo "no Wine in $PROTON"; exit 1; }

WORK="$(mktemp -d /tmp/vkpost-proton-wayland-tests-XXXXXX)"
SWAY_PID=""
KEYS_PID=""
INPUT_PID=""
XVFB_PID=""
PASSED=0
FAILED=0
cleanup() {
    "$PROTON/bin/wineserver" -k 2>/dev/null
    [ -n "$KEYS_PID" ] && kill "$KEYS_PID" 2>/dev/null
    [ -n "$INPUT_PID" ] && kill "$INPUT_PID" 2>/dev/null
    [ -n "$SWAY_PID" ] && kill "$SWAY_PID" 2>/dev/null
    [ -n "$XVFB_PID" ] && kill "$XVFB_PID" 2>/dev/null
    # wineserver may still be writing the prefix
    wait 2>/dev/null
    if [ "$FAILED" = 0 ]; then rm -rf "$WORK" 2>/dev/null; else echo "logs and screenshots are in $WORK (kept)"; fi
}
trap cleanup EXIT

pass() { echo "PASS  $1"; PASSED=$((PASSED + 1)); }
fail() {
    echo "FAIL  $1: $2"
    FAILED=$((FAILED + 1))
    [ -f "$WORK/$1.log" ] && { echo "---- last lines of $1.log"; tail -n 25 "$WORK/$1.log" | sed 's/^/    /'; }
}
finish() { if [ -z "$problems" ]; then pass "$name"; else fail "$name" "$problems"; fi; }

# whether a PNG has at least 5000 pixels of the color r,g,b (within 3 per channel)
has_color() {
    python3 -I -c 'import sys
from PIL import Image
image = Image.open(sys.argv[1]).convert("RGB")
want = [int(c) for c in sys.argv[2].split(",")]
found = sum(n for n, color in image.getcolors(1 << 24) if all(abs(a - b) <= 3 for a, b in zip(color, want)))
sys.exit(found < 5000)' "$1" "$2" 2>/dev/null
}
ORIGINAL_TOP="204,51,51"
ORIGINAL_BOTTOM="51,51,204"
GRAY="effects=color;colorSaturation=0;osd=off"
GRAY_TOP="84,84,84"
GRAY_BOTTOM="62,62,62"

export XDG_RUNTIME_DIR="$WORK/runtime" HOME="$WORK/home" WINEPREFIX="$WORK/prefix"
mkdir -m 700 "$XDG_RUNTIME_DIR"
mkdir "$HOME"
unset DISPLAY
printf 'output HEADLESS-1 mode --custom 1280x720@75Hz\nseat * pointer_constraint enable\nxwayland disable\nfor_window [title="dxtest window"] floating enable\n' >"$WORK/sway.conf"
WLR_BACKENDS=headless WLR_LIBINPUT_NO_DEVICES=1 WLR_RENDERER=pixman sway -c "$WORK/sway.conf" >"$WORK/sway.log" 2>&1 &
SWAY_PID=$!
for _ in $(seq 100); do
    WAYLAND_DISPLAY="$(find "$XDG_RUNTIME_DIR" -name 'wayland-[0-9]' -printf '%f' -quit)"
    [ -n "$WAYLAND_DISPLAY" ] && break
    sleep 0.1
done
[ -n "$WAYLAND_DISPLAY" ] || { echo "sway did not start:"; tail -n 20 "$WORK/sway.log"; exit 1; }
export WAYLAND_DISPLAY
# a keyboard for the seat (virtual), with a key held that the programs don't use
wtype -P Shift_L -s 3600000 &
KEYS_PID=$!

# a keyboard and a mouse for the settings menu's tests
gcc -O1 -o "$WORK/send-input" "$SRC/tests/wayland/send_input.c" $(pkg-config --cflags --libs wayland-client xkbcommon) || { echo "can't build send_input"; exit 1; }
mkfifo "$WORK/input"
"$WORK/send-input" <"$WORK/input" >"$WORK/input-done" 2>"$WORK/send-input.log" &
INPUT_PID=$!
exec 9>"$WORK/input"

# what the proton script sets with PROTON_ENABLE_WAYLAND=1. The last but one makes Proton scale the pictures of Vulkan and
# Direct3D games to their size on the screen itself; other Protons and older ones leave that to the compositor
export WINE_GRAPHICS_DRIVER=wayland WINE_USE_EGL=1 WINE_DISABLE_FULLSCREEN_HACK=1 WINE_DISABLE_VULKAN_FULLSCREEN_HACK=0 WINE_MOVE_HACK=1
for setting in WINE_USE_EGL WINE_DISABLE_FULLSCREEN_HACK WINE_DISABLE_VULKAN_FULLSCREEN_HACK WINE_MOVE_HACK; do
    [ ! -e "$PROTON/../proton" ] || grep -q "\"$setting\"" "$PROTON/../proton" || { echo "the proton script doesn't set $setting any more: look at what it does now"; exit 1; }
done
export WINEDLLOVERRIDES="d3d8,d3d9,d3d10core,d3d11,dxgi,d3d12,d3d12core=n;winewayland.drv=b;mscoree,mshtml="
export WINEDEBUG=-all,warn+seh DXVK_LOG_LEVEL=warn VKD3D_DEBUG=warn
export LD_LIBRARY_PATH="$PROTON/lib/x86_64-linux-gnu:$PROTON/lib/i386-linux-gnu"
VK_DRIVER_FILES="$(ls /usr/share/vulkan/icd.d/lvp_icd*.json | paste -sd:)"
export VK_DRIVER_FILES

echo "== GE-Proton $(cat "$PROTON/../version" 2>/dev/null)"
WINEDEBUG=-all timeout 300 "$PROTON/bin/wine" wineboot -i >"$WORK/wineboot.log" 2>&1 || { echo "wineboot failed:"; tail -n 20 "$WORK/wineboot.log"; exit 1; }

# start <name> <bits> <api> <frames> [VARIABLE=value...]: starts the program ($APP_PID) and waits for 10 frames
start() {
    local name="$1" bits="$2" api="$3" frames="$4"
    shift 4
    (cd "$WORK/app$bits" && exec env XDG_DATA_HOME="$WORK/data$bits" "$@" timeout 120 "$PROTON/bin/wine" dxtest.exe --api "$api" --frames "$frames" --faults "${WINDOWS_FAULTS:-0}" \
        --size "${SIZE:-320x240}" --fullscreen "${FULLSCREEN:-0}" --input "${INPUT:-0}" --lines "${LINES_DRAWN:-0}" --window "${WINDOW:-none}" --gamma "${GAMMA:-0}" --resolutions "${RESOLUTIONS:-0}") \
        >"$WORK/$name.log" 2>&1 &
    APP_PID=$!
    for _ in $(seq 1200); do
        grep -qa '10 frames drawn' "$WORK/$name.log" && { sleep 0.5; return 0; }
        kill -0 "$APP_PID" 2>/dev/null || return 1
        sleep 0.1
    done
    return 1
}
# waits for the program and adds what went wrong to $problems
SLOW_ENDS=0
finished() {
    wait "$APP_PID"
    local code=$?
    # Wine's server kills a process that isn't gone half a second after its end. Here, where the processor draws, that can
    # happen now and then. If it's more than that, something hangs
    if [ "$code" = 137 ] && grep -qa '^frames done' "$WORK/$1.log" && [ $((SLOW_ENDS += 1)) -le 2 ]; then
        echo "      $1: done, but too slow to end for Wine"
        code=0
    fi
    [ "$code" = 0 ] || problems+="exit code $code; "
    grep -qa '^frames done' "$WORK/$1.log" || problems+="the program didn't finish; "
    grep -qa 'Exception 0xc0000005 at.*winewayland' "$WORK/$1.log" && problems+="Wine's Wayland driver crashed; "
    [ -z "${CRASHES:-}" ] && grep -qa 'vkPost err' "$WORK/$1.log" && problems+="$(grep -am1 'vkPost err' "$WORK/$1.log"); "
    # the desktop process has no window driver, or Wine chose another one
    grep -qa 'no driver could be loaded' "$WORK/$1.log" && problems+="Wine's Wayland driver wasn't used; "
}
# commands for tests/wayland/send_input.c, and what the program printed about its input since the last call
send() { printf '%s\n' "$@" "sleep 200" >&9; }
SEEN=0
input() {
    local got
    # until the commands are done and nothing more comes
    printf 'done %s\n' "$RANDOM" >&9
    for _ in $(seq 100); do
        [ -s "$WORK/input-done" ] && [ "$(wc -l <"$WORK/input-done")" -gt "${ROUNDS:-0}" ] && break
        sleep 0.1
    done
    ROUNDS="$(wc -l <"$WORK/input-done")"
    sleep 0.5
    got="$(sed 's/\r//' "$WORK/$name.log" | grep -a '^input: ' | tail -n "+$((SEEN + 1))" | sed 's/^input: //;s/^moved .*/moved/' | uniq | paste -sd, -)"
    SEEN="$(grep -ac '^input: ' "$WORK/$name.log")"
    [ "${3:-}" = ignore ] || [ "$got" = "$1" ] || problems+="$2: the game got \"$got\" instead of \"$1\"; "
}
colors() {
    grim "$WORK/$1.png" 2>/dev/null
    has_color "$WORK/$1.png" "$2" || problems+="no $2 on the screen; "
    has_color "$WORK/$1.png" "$3" || problems+="no $3 on the screen; "
}

# scaled <name of the log> <picture> [size]: whether the game's picture was scaled down once, by vkPost or with its filter in
# Proton: a picture that Proton has scaled already and vkPost scales again is half as large as the screen, and the compositor
# makes it larger. It's blurred then: the edge between the picture's halves is more than a pixel on each side
scaled() {
    local by
    by="$(grep -ac "supersampling: the game renders at .*, scaled down to ${3:-1280x720}\|supersampling: vkPost's filter scales" "$WORK/$1.log")"
    [ "$by" -gt 0 ] || problems+="vkPost's filter didn't scale it; "
    by="$(sed 's/\r//' "$WORK/$1.log" | grep -a 'supersampling: the game renders at' | grep -v "scaled down to ${3:-1280x720}\$" | head -n 1)"
    [ -z "$by" ] || problems+="$by; "
    python3 -I -c 'import sys
from PIL import Image
image = Image.open(sys.argv[1]).convert("RGB")
w, h = image.size
near = lambda a, b: sum(abs(x - y) for x, y in zip(image.getpixel((w // 2, a)), image.getpixel((w // 2, b)))) <= 6
sys.exit(not (near(h // 2 - 2, h // 2 - 8) and near(h // 2 + 1, h // 2 + 8)))' "$2" || problems+="the edge between the halves is blurred; "
}

# supersampled <X11 or Wayland> <bits> <api>
supersampled() {
    local where="$1" bits="$2" api="$3"
    name="supersampling-$where-$api-$bits${4:-}"
    problems=""
    new_desktop
    if SIZE=2560x1440 FULLSCREEN=1 start "$name" "$bits" "$api" 250 ENABLE_VKPOST=1 VKPOST_LOG_LEVEL=info LD_PRELOAD="$GL_LIBRARIES" \
        VKPOST_CONFIG="$GRAY;supersampling=2"; then
        if [ "$where" = wayland ]; then
            colors "$name" "$GRAY_TOP" "$GRAY_BOTTOM"
        else
            import -window root "$WORK/$name.png"
        fi
        fills_screen "$WORK/$name.png" || problems+="the picture doesn't fill the screen; "
        scaled "$name" "$WORK/$name.png"
    else
        problems+="no frames drawn; "
    fi
    finished "$name"
    grep -qa '^display mode: changed' "$WORK/$name.log" || problems+="the game couldn't choose 2560x1440; "
    grep -qa "supersampling: 2560x1440 is in the game's list of resolutions" "$WORK/$name.log" || problems+="vkPost didn't add the resolution; "
    finish
    new_desktop
}
# Wine's desktop gets its size when the first program starts, and stays for a while after the last one
new_desktop() { "$PROTON/bin/wineserver" -k 2>/dev/null; "$PROTON/bin/wineserver" -w 2>/dev/null; }

# shot <X11 or Wayland> <file>
shot() { if [ "$1" = wayland ]; then grim "$2"; else import -window root "$2"; fi; }
# lines <file> <width and height of the picture> <gray> [by how much it may be off]: whether the lines that the program draws
# in the lower half are this gray, in a picture of that size somewhere on the screen, and its upper half is as it drew it.
# Prints what is wrong
lines() {
    python3 -I -c 'import sys
from PIL import Image
image = Image.open(sys.argv[1]).convert("RGB")
width, height = map(int, sys.argv[2].split("x"))
gray, off = int(sys.argv[3]), int(sys.argv[4])
w, h = image.size
pixels = image.load()
red = [(x, y) for y in range(h) for x in range(w) if all(abs(a - b) <= 2 for a, b in zip(pixels[x, y], (int(sys.argv[5]), 51 if sys.argv[5] == "204" else 64, 51 if sys.argv[5] == "204" else 64)))]
if not red:
    sys.exit(print("no picture"))
left, right, top, bottom = min(x for x, y in red), max(x for x, y in red), min(y for x, y in red), max(y for x, y in red)
if abs(right - left + 1 - width) > 2 or abs(2 * (bottom - top + 1) - height) > 6:
    sys.exit(print("its size on the screen is %dx%d" % (right - left + 1, 2 * (bottom - top + 1))))
colors = image.crop((left + 8, bottom + 8, right - 8, bottom + height // 4 - 8)).getcolors(256) or []
if not colors or any(abs(c - gray) > off for _, color in colors for c in color):
    print("the lines are", sorted(colors, reverse=True)[:3])' "$1" "$2" "$3" "${4:-2}" "${5:-204}"
}

# windowed <X11 or Wayland> <bits> <api>: windows with supersampling. One that can be resized becomes larger for the game, and
# is as large on the screen as the game made it; the size that it got is no reason to make it larger still with the next
# start; for one that can't be resized the player is told what to choose
windowed() {
    local where="$1" bits="$2" api="$3" problem
    rm -rf "$WORK/cache-windows"
    for run in first second; do
        name="window-$run-$where-$api-$bits${4:-}"
        problems=""
        new_desktop
        if [ "$run" = first ]; then size=640x400 expected=640x400; else size=1280x800 expected=640x400; fi
        if SIZE="$size" WINDOW=resizable LINES_DRAWN=1 start "$name" "$bits" "$api" 220 ENABLE_VKPOST=1 VKPOST_LOG_LEVEL=info LD_PRELOAD="$GL_LIBRARIES" \
            XDG_CACHE_HOME="$WORK/cache-windows" VKPOST_CONFIG="effects=none;osd=off;supersampling=2"; then
            for _ in $(seq 100); do { [ "$run" = second ] || grep -qa '^picture: 1280x800' "$WORK/$name.log"; } && break; sleep 0.1; done
            sleep 1
            shot "$where" "$WORK/$name.png"
            problem="$(lines "$WORK/$name.png" "$expected" 188)"
            [ -z "$problem" ] || problems+="$problem; "
            [ "$api" = opengl ] || ! sed 's/\r//' "$WORK/$name.log" | grep -a 'supersampling: the game renders at' | grep -qv 'at 1280x800, scaled down to 640x400$\|at 640x400, scaled down to 320x200$' ||
                problems+="it was scaled to another size; "
        else
            problems+="no frames drawn; "
        fi
        finished "$name"
        grep -qa '^last: 1280x800 .*picture 1280x800' "$WORK/$name.log" || problems+="$(grep -am1 '^last' "$WORK/$name.log"); "
        finish
    done
    name="window-fixed-$where-$api-$bits${4:-}"
    problems=""
    new_desktop
    SIZE=640x400 WINDOW=fixed RESOLUTIONS=1 start "$name" "$bits" "$api" 60 ENABLE_VKPOST=1 VKPOST_LOG_LEVEL=info LD_PRELOAD="$GL_LIBRARIES" \
        XDG_CACHE_HOME="$WORK/cache-windows" VKPOST_CONFIG="effects=none;osd=off;supersampling=2" || problems+="no frames drawn; "
    finished "$name"
    grep -qa 'supersampling: choose 1280x800 in the game' "$WORK/$name.log" || problems+="the player isn't told what to choose; "
    # (the X server here has no monitor)
    [ "$where" = x11 ] || grep -qa '^monitor: 2560x1440' "$WORK/$name.log" || problems+="the monitor says it has other pixels: $(grep -am1 '^monitor' "$WORK/$name.log"); "
    grep -qa '^last: 640x400 .*picture 640x400' "$WORK/$name.log" || problems+="$(grep -am1 '^last' "$WORK/$name.log"); "
    finish
}

# opengl <X11 or Wayland> <bits>: OpenGL programs with supersampling. vkPost's filter scales their picture, which shows with
# supersamplingSharpness: lines as fine as 1.5 pixels are even without it, and have contrast with it
opengl() {
    local where="$1" bits="$2" problem gray spread gamma
    # name, supersampling, sharpness, the gray and by how much it may be off, gamma
    while read -r name times sharpness gray spread gamma; do
        name="opengl-$name-$where-$bits${3:-}"
        # (Wine has no gamma ramps on Wayland)
        [ "$gamma" = 1 ] && [ "$where" = wayland ] && continue
        problems=""
        new_desktop
        if SIZE=desktop LINES_DRAWN=1 GAMMA="$gamma" start "$name" "$bits" opengl 60 ENABLE_VKPOST=1 VKPOST_LOG_LEVEL=info LD_PRELOAD="$GL_LIBRARIES" \
            VKPOST_CONFIG="effects=none;osd=off;supersampling=$times;supersamplingSharpness=$sharpness"; then
            shot "$where" "$WORK/$name.png"
            problem="$(lines "$WORK/$name.png" 1280x720 "$gray" "$spread" "$([ "$gamma" = 1 ] && echo 255 || echo 204)")"
            [ -z "$problem" ] || problems+="$problem; "
            [ "$sharpness" != 1 ] || [ -n "$(lines "$WORK/$name.png" 1280x720 "$gray" 3)" ] || problems+="it isn't sharper; "
        else
            problems+="no frames drawn; "
        fi
        finished "$name"
        grep -qa '^\(wrong\|error\): ' "$WORK/$name.log" && problems+="$(grep -am1 '^\(wrong\|error\): ' "$WORK/$name.log"); "
        grep -qa 'supersampling: the game renders at' "$WORK/$name.log" || problems+="vkPost didn't scale it; "
        finish
    done <<'END'
x2 2 0.7 188 2 0
x1.5-soft 1.5 0 188 3 0
x1.5-sharp 1.5 1 188 14 0
gamma 2 0.7 235 3 1
END
}

# opengl_upscaled <X11 or Wayland> <bits>: OpenGL programs in fullscreen with a lower resolution than the screen's. vkPost
# upscales them where Proton would stretch them: with fsr the picture isn't the same as Proton's, and with integer every pixel of
# the game's is one of the screen's here (640x480 has 1.5 times as much room), in the middle of what Proton gives it
opengl_upscaled() {
    local where="$1" bits="$2" problem upscale resolution gamma
    while read -r name upscale resolution gamma; do
        name="opengl-upscaled-$name-$where-$bits${3:-}"
        # (Wine has no gamma ramps on Wayland)
        [ "$gamma" = 1 ] && [ "$where" = wayland ] && continue
        problems=""
        new_desktop
        if SIZE="$resolution" FULLSCREEN=1 LINES_DRAWN=1 GAMMA="$gamma" start "$name" "$bits" opengl 60 ENABLE_VKPOST=1 VKPOST_LOG_LEVEL=info LD_PRELOAD="$GL_LIBRARIES" \
            VKPOST_CONFIG="effects=none;osd=off;upscale=$upscale"; then
            shot "$where" "$WORK/$name.png"
            problem="$(python3 -I -c 'import sys
from PIL import Image, ImageChops
image = Image.open(sys.argv[1]).convert("RGB")
near = lambda p, want: all(abs(a - b) <= 4 for a, b in zip(image.getpixel(p), want))
red = (255, 64, 64) if sys.argv[3] == "1" else (204, 51, 51)
problems = []
if image.size != (1280, 720):
    problems.append("the screen has %dx%d" % image.size)
elif sys.argv[2] == "integer":
    if not all(near(p, red) for p in ((323, 123), (956, 123), (640, 350))) or near((317, 130), red) or near((640, 116), red):
        problems.append("the picture is not in the middle")
    row = [image.getpixel((x, 480)) for x in range(324, 956)]
    if any((min(a) < 250 or max(b) > 5) and (min(b) < 250 or max(a) > 5) for a, b in zip(row, row[1:])):
        problems.append("the lines are not as sharp as the game has them: %s" % row[:4])
else:
    if not all(near(p, red) for p in ((3, 3), (1276, 3), (640, 340))):
        problems.append("the picture does not fill the screen")
    if sys.argv[2] != "off":
        other = ImageChops.difference(image, Image.open(sys.argv[4]).convert("RGB")).getextrema()
        if max(high for _, high in other) < 20:
            problems.append("it is the picture that Proton makes")
print("; ".join(problems))' "$WORK/$name.png" "$upscale" "$gamma" "$WORK/opengl-upscaled-off-$where-$bits${3:-}.png" 2>&1)"
            [ -z "$problem" ] || problems+="$problem; "
        else
            problems+="no frames drawn; "
        fi
        finished "$name"
        grep -qa '^display mode: changed' "$WORK/$name.log" || problems+="the game couldn't choose $resolution; "
        grep -qa '^\(wrong\|error\): ' "$WORK/$name.log" && problems+="$(grep -am1 '^\(wrong\|error\): ' "$WORK/$name.log"); "
        [ "$upscale" = off ] || grep -qa "upscaling ($upscale): the game renders at $resolution, the window is" "$WORK/$name.log" || problems+="vkPost didn't upscale it; "
        finish
    done <<'END'
off off 960x540 0
fsr fsr 960x540 0
nis nis 960x540 0
integer integer 640x480 0
gamma integer 640x480 1
END
}

# supersampled_desktop <X11 or Wayland> <bits>: a program that takes the desktop's size (borderless) renders at the larger one,
# and lines as fine as its pixels are an even gray on the screen, as bright as half of them are: neither left out (what
# Proton does on X11) nor darker (what a desktop does, it doesn't average light)
supersampled_desktop() {
    local where="$1" bits="$2"
    name="supersampling-desktop-$where-$bits${3:-}"
    problems=""
    new_desktop
    if SIZE=desktop LINES_DRAWN=1 start "$name" "$bits" d3d9 100 ENABLE_VKPOST=1 VKPOST_LOG_LEVEL=info LD_PRELOAD="$GL_LIBRARIES" \
        VKPOST_CONFIG="effects=none;osd=off;supersampling=2"; then
        if [ "$where" = wayland ]; then grim "$WORK/$name.png"; else import -window root "$WORK/$name.png"; fi
        lines="$(python3 -I -c 'import sys
from PIL import Image
image = Image.open(sys.argv[1]).convert("RGB")
w, h = image.size
colors = image.crop((8, h // 2 + 8, w - 8, h * 3 // 4 - 8)).getcolors(64) or []
good = colors and all(abs(c - 188) <= 2 for _, color in colors for c in color) and image.getpixel((3, 3)) == image.getpixel((w - 4, 3)) == (204, 51, 51)
print("" if good else colors[:4])' "$WORK/$name.png")"
        [ -z "$lines" ] || problems+="the lines aren't an even gray: $lines; "
        scaled "$name" "$WORK/$name.png"
    else
        problems+="no frames drawn; "
    fi
    finished "$name"
    grep -qa '^size: 2560x1440' "$WORK/$name.log" || problems+="the desktop doesn't have 2560x1440 pixels: $(grep -am1 '^size' "$WORK/$name.log"); "
    finish
    # without the option it's as large as the screen again
    name="supersampling-desktop-off-$where-$bits${3:-}"
    problems=""
    new_desktop
    SIZE=desktop start "$name" "$bits" d3d9 60 ENABLE_VKPOST=1 LD_PRELOAD="$GL_LIBRARIES" VKPOST_CONFIG="effects=none;osd=off" || problems+="no frames drawn; "
    finished "$name"
    grep -qa '^size: 1280x720' "$WORK/$name.log" || problems+="$(grep -am1 '^size' "$WORK/$name.log") instead of the screen's 1280x720; "
    finish
}
# overlaid <bits>: supersampling with another layer between Proton and vkPost that wants more of the swapchain's pictures, like
# MangoHud and OBS (issue #80: the picture was scaled down twice then). With GE-Proton, which says that it scales the picture
# itself; without its variable; and with other Protons, which don't scale it
overlaid() {
    local bits="$1" layers="$WORK/overlay$1" proton
    mkdir -p "$layers"
    gcc "-m$bits" -shared -fPIC -O1 -fvisibility=hidden -o "$layers/overlay.so" "$SRC/tests/overlay_test_layer.c" ||
        { name="supersampling-overlay-$bits" problems="can't build the test layer"; finish; return; }
    printf '{"file_format_version": "1.1.2", "layer": {"name": "VK_LAYER_VKPOST_test_overlay", "type": "GLOBAL", "library_path": "%s", "api_version": "1.3.0", "implementation_version": "1", "description": "asks for more usages", "functions": {"vkGetInstanceProcAddr": "vkPostTestOverlay_GetInstanceProcAddr", "vkGetDeviceProcAddr": "vkPostTestOverlay_GetDeviceProcAddr"}, "enable_environment": {"VKPOST_TEST_OVERLAY": "1"}, "disable_environment": {"DISABLE_VKPOST_TEST_OVERLAY": "1"}}}\n' \
        "$layers/overlay.so" >"$layers/overlay.json"
    for proton in ge ge-unsaid other; do
        for api in d3d9 d3d11 d3d12; do
            [ "$proton" = ge ] || [ "$api" = d3d9 ] || continue
            name="supersampling-overlay-$proton-$api-$bits"
            problems=""
            new_desktop
            if (
                case "$proton" in
                    ge-unsaid) unset WINE_DISABLE_VULKAN_FULLSCREEN_HACK WINE_DISABLE_FULLSCREEN_HACK ;;
                    other) export WINE_DISABLE_VULKAN_FULLSCREEN_HACK=1 ;;
                esac
                SIZE=2560x1440 FULLSCREEN=1 LINES_DRAWN=1 start "$name" "$bits" "$api" 250 ENABLE_VKPOST=1 VKPOST_LOG_LEVEL=debug LD_PRELOAD="$GL_LIBRARIES" \
                    VK_IMPLICIT_LAYER_PATH="$layers:$WORK/data$bits/vulkan/implicit_layer.d" VKPOST_TEST_OVERLAY=1 VKPOST_CONFIG="effects=none;osd=off;supersampling=2" || exit 1
                shot wayland "$WORK/$name.png"
                wait "$APP_PID"
                echo "$?" >"$WORK/$name.exit"
            ); then
                scaled "$name" "$WORK/$name.png"
                # one-pixel lines become an even gray when the picture is scaled down once, over the whole screen (the program
                # doesn't draw them with Direct3D 12)
                lines="$([ "$api" = d3d12 ] || lines "$WORK/$name.png" 1280x720 188)"
                [ -z "$lines" ] || problems+="$lines; "
            else
                problems+="no frames drawn; "
            fi
            [ "$(cat "$WORK/$name.exit" 2>/dev/null)" = 0 ] || problems+="exit code $(cat "$WORK/$name.exit" 2>/dev/null); "
            # it is where it has to be: what it adds (1 and 16) arrives at vkPost
            python3 -I -c 'import re, sys
usages = [int(u) for u in re.findall(rb"vkCreateSwapchainKHR.*usage (\d+)", open(sys.argv[1], "rb").read())]
sys.exit(not usages or any(u & 17 != 17 for u in usages))' "$WORK/$name.log" || problems+="the test layer isn't in use; "
            grep -qa 'vkPost err' "$WORK/$name.log" && problems+="$(grep -am1 'vkPost err' "$WORK/$name.log"); "
            finish
        done
    done
    new_desktop
}

# screens <bits>: a second screen, which is larger, on the left of the game's. They don't overlap after the game has changed
# the resolution, and the game's picture is scaled to its own screen. And the next start finds the desktop as it was
screens() {
    local bits="$1" socket second
    socket="$(find "$XDG_RUNTIME_DIR" -name 'sway-ipc*' -print -quit)"
    swaymsg -q -s "$socket" create_output
    # (sway counts on: it's HEADLESS-3 the second time)
    second="$(swaymsg -r -s "$socket" -t get_outputs | grep -o '"HEADLESS-[0-9]*"' | tr -d '"' | grep -v '^HEADLESS-1$' | tail -n 1)"
    swaymsg -q -s "$socket" -- output "$second" mode --custom 1920x1080@60Hz position 0 0
    swaymsg -q -s "$socket" -- output HEADLESS-1 position 1920 0
    swaymsg -q -s "$socket" focus output HEADLESS-1
    for proton in ge other; do
        [ "$proton" = ge ] || export WINE_DISABLE_VULKAN_FULLSCREEN_HACK=1
        new_desktop
        for size in 2560x1440 1280x720 desktop; do
            name="supersampling-screens-$proton-$size-$bits"
            problems=""
            if SIZE="$size" FULLSCREEN="$([ "$size" = desktop ] && echo 0 || echo 1)" LINES_DRAWN=1 start "$name" "$bits" d3d9 100 WAYLANDDRV_PRIMARY_MONITOR=HEADLESS-1 \
                ENABLE_VKPOST=1 VKPOST_LOG_LEVEL=info LD_PRELOAD="$GL_LIBRARIES" VKPOST_CONFIG="effects=none;osd=off;supersampling=2"; then
                grim -o HEADLESS-1 "$WORK/$name.png"
                if [ "$size" != 1280x720 ]; then
                    scaled "$name" "$WORK/$name.png"
                    lines="$(lines "$WORK/$name.png" 1280x720 188)"
                    [ -z "$lines" ] || problems+="$lines; "
                fi
            else
                problems+="no frames drawn; "
            fi
            finished "$name"
            [ "$size" != desktop ] || grep -qa '^size: 2560x1440' "$WORK/$name.log" || problems+="the next start: $(grep -am1 '^size' "$WORK/$name.log"); "
            expected="screens: ${size/desktop/2560x1440} at 0,0 3840x2160 at -3840,0"
            grep -qa "^$expected" "$WORK/$name.log" || problems+="$(grep -am1 '^screens' "$WORK/$name.log" | tr -d '\r') instead of $expected; "
            finish
        done
    done
    export WINE_DISABLE_VULKAN_FULLSCREEN_HACK=0
    new_desktop
    swaymsg -q -s "$socket" output "$second" unplug
    swaymsg -q -s "$socket" -- output HEADLESS-1 position 0 0
}
# whether a picture is the program's in gray, up to all four corners but for the edge between its halves
fills_screen() {
    python3 -I -c 'import sys
from PIL import Image
image = Image.open(sys.argv[1]).convert("RGB")
near = lambda p, want: all(abs(a - b) <= 3 for a, b in zip(image.getpixel(p), want))
w, h = image.size
sys.exit(not (all(near((x, y), (84, 84, 84)) for x in (3, w - 4) for y in (3, h // 2 - 8)) and all(near((x, y), (62, 62, 62)) for x in (3, w - 4) for y in (h // 2 + 8, h - 4))))' "$1"
}
GL_LIBRARIES="$BUILD_DIR/src/libvkpost-gl.so${BUILD32_DIR:+ $BUILD32_DIR/src/libvkpost-gl.so}"

for bits in 64 32; do
    if [ "$bits" = 64 ]; then
        layer="$BUILD_DIR/src/libvkpost.so" cc=x86_64-w64-mingw32-gcc arch=x86_64-windows
    else
        [ -n "$BUILD32_DIR" ] || continue
        layer="$BUILD32_DIR/src/libvkpost.so" cc=i686-w64-mingw32-gcc arch=i386-windows
    fi
    mkdir -p "$WORK/app$bits" "$WORK/data$bits/vulkan/implicit_layer.d"
    "$cc" -O2 -o "$WORK/app$bits/dxtest.exe" "$SRC/tests/windows/dxtest.c" -ld3d9 -ld3d11 -ld3d12 -ldxgi -lopengl32 -lgdi32 || { echo "can't build dxtest.exe"; exit 1; }
    cp "$PROTON/lib/wine/dxvk/$arch"/*.dll "$PROTON/lib/wine/vkd3d-proton/$arch"/*.dll "$PROTON/lib/vkd3d/$arch"/*.dll "$WORK/app$bits/" ||
        { echo "GE-Proton doesn't have DXVK or VKD3D-Proton where they are expected"; exit 1; }
    sed "s|\"library_path\": \"[^\"]*\"|\"library_path\": \"$layer\"|" "$BUILD_DIR/config/vkPost.json" \
        >"$WORK/data$bits/vulkan/implicit_layer.d/vkPost.json"

    for api in d3d9 d3d11 d3d12; do
        name="$api-$bits-without"
        problems=""
        if start "$name" "$bits" "$api" 200; then colors "$name" "$ORIGINAL_TOP" "$ORIGINAL_BOTTOM"; else problems+="no frames drawn; "; fi
        finished "$name"
        finish
        [ -n "$problems" ] && continue

        name="$api-$bits"
        problems=""
        if start "$name" "$bits" "$api" 200 ENABLE_VKPOST=1 VKPOST_LOG_LEVEL=info VKPOST_CONFIG="$GRAY"; then
            colors "$name" "$GRAY_TOP" "$GRAY_BOTTOM"
        else
            problems+="no frames drawn; "
        fi
        finished "$name"
        grep -qa 'vkPost info:  using Wayland key input' "$WORK/$name.log" || problems+="vkPost didn't get the game's Wayland connection; "
        finish
    done

    name="adaptive-$bits"
    problems=""
    start "$name" "$bits" d3d11 400 ENABLE_VKPOST=1 VKPOST_LOG_LEVEL=info VKPOST_CONFIG="effects=;frameGeneration=adaptive;osd=off" || problems+="no frames drawn; "
    finished "$name"
    grep -qa 'the screen shows 75 frames a second' "$WORK/$name.log" ||
        problems+="the refresh rate isn't the screen's 75 Hz ($(grep -am1 'the screen' "$WORK/$name.log")); "
    finish

    # a game in fullscreen at a lower resolution than the screen: vkPost upscales it to the screen's instead of Proton
    for api in d3d9 d3d11 d3d12; do
        name="upscale-$api-$bits"
        problems=""
        if SIZE=960x540 FULLSCREEN=1 start "$name" "$bits" "$api" 250 ENABLE_VKPOST=1 VKPOST_LOG_LEVEL=info LD_PRELOAD="$GL_LIBRARIES" \
            VKPOST_CONFIG="$GRAY;upscale=fsr;renderResolution=960x540"; then
            colors "$name" "$GRAY_TOP" "$GRAY_BOTTOM"
            fills_screen "$WORK/$name.png" || problems+="the picture doesn't fill the screen; "
        else
            problems+="no frames drawn; "
        fi
        finished "$name"
        grep -qa 'upscale: the game renders at 960x540, upscaled to 1280x720' "$WORK/$name.log" || problems+="not upscaled ($(grep -am1 'upscale:' "$WORK/$name.log")); "
        finish
    done

    # supersampling: with the library of the vkpost command, Windows' list of resolutions has one that's larger than the
    # screen, and a game in fullscreen at that resolution is on the screen as a whole
    for api in d3d9 d3d11 d3d12; do supersampled "wayland" "$bits" "$api"; done
    supersampled_desktop "wayland" "$bits"
    overlaid "$bits"
    screens "$bits"
    for api in d3d9 d3d11 opengl; do windowed "wayland" "$bits" "$api"; done
    opengl "wayland" "$bits"
    opengl_upscaled "wayland" "$bits"
    # the other way round: Proton doesn't scale the pictures of Vulkan and Direct3D games, as in other ones, so vkPost
    # does it; and it scales OpenGL games, as with Steam's overlay
    if [ "$bits" = 64 ]; then
        export WINE_DISABLE_VULKAN_FULLSCREEN_HACK=1 WINE_DISABLE_OPENGL_FULLSCREEN_HACK=0
        for api in d3d9 d3d11 d3d12; do supersampled "wayland" "$bits" "$api" -other; done
        supersampled_desktop "wayland" "$bits" -other
        for api in d3d9 d3d11 opengl; do windowed "wayland" "$bits" "$api" -other; done
        opengl "wayland" "$bits" -other
        opengl_upscaled "wayland" "$bits" -other
        export WINE_DISABLE_VULKAN_FULLSCREEN_HACK=0
        unset WINE_DISABLE_OPENGL_FULLSCREEN_HACK
    fi
    new_desktop

    name="clipboard-$bits"
    problems=""
    if start "$name" "$bits" d3d11 2000 ENABLE_VKPOST=1 VKPOST_LOG_LEVEL=info \
        VKPOST_CONFIG="$GRAY;screenshotAtFrame=60;screenshotClipboard=on;screenshotDir=$WORK/$name;fpsLimit=60"; then
        for _ in $(seq 100); do
            grep -qa 'screenshot copied to the clipboard' "$WORK/$name.log" && break
            sleep 0.1
        done
        timeout 10 wl-paste --type image/png >"$WORK/$name.png" 2>"$WORK/wl-paste.err"
        has_color "$WORK/$name.png" "$GRAY_TOP" || problems+="the clipboard doesn't have the screenshot ($(grep -am1 clipboard "$WORK/$name.log"), wl-paste: $(tr '\n' ' ' <"$WORK/wl-paste.err")); "
    else
        problems+="no frames drawn; "
    fi
    finished "$name"
    finish

    # The settings menu's keys and the mouse don't reach the game while it is open, other keys do. In the second round the
    # game has the mouse for itself (raw input): its camera doesn't move, and the mouse works in the menu
    for mode in 1 2; do
        name="menu-input-$mode-$bits"
        problems=""
        if SIZE=1280x720 INPUT=$mode start "$name" "$bits" d3d11 100000 ENABLE_VKPOST=1 VKPOST_LOG_LEVEL=info XDG_CACHE_HOME="$WORK/cache-menu" \
            VKPOST_CONFIG="effects=cas;menuKey=End;fpsLimit=60"; then
            send "at 640 360 1280 720" "sleep 300"
            input "" "at the start" ignore
            send "key 103" "click" "wheel 1" "move 7 5"
            [ "$mode" = 1 ] && expected="key 26 down,key 26 up,click,wheel" || expected="key 26 down,key 26 up,click,wheel,moved"
            input "$expected" "without the menu"
            send "key 107" "sleep 300" "move -500 -240" "key 103" "key 108" "click" "wheel 1" "move 9 9" "key 57"
            input "key 23 down,key 23 up,key 20 down,key 20 up" "with the menu (only the key that opens it and Space)"
            grep -qa 'settings menu opened' "$WORK/$name.log" || problems+="End didn't open the menu; "
            send "key 107" "sleep 300"
            input "" "closing the menu"
            grep -qa 'settings menu closed' "$WORK/$name.log" || problems+="End didn't close the menu; "
            send "key 103" "click" "wheel 1" "move 7 5"
            [ "$mode" = 1 ] && expected="key 26 down,key 26 up,click,wheel" || expected="key 26 down,key 26 up,click,wheel,moved"
            input "$expected" "after the menu"
        else
            problems+="no frames drawn; "
        fi
        kill "$APP_PID" 2>/dev/null
        "$PROTON/bin/wineserver" -k 2>/dev/null
        wait "$APP_PID" 2>/dev/null
        grep -qa 'Exception 0xc0000005 at.*winewayland' "$WORK/$name.log" && problems+="Wine's Wayland driver crashed; "
        grep -qa 'vkPost err' "$WORK/$name.log" && problems+="$(grep -am1 'vkPost err' "$WORK/$name.log"); "
        finish
    done

    # Windows exceptions in another thread, without vkPost and while its crash guard is in use for every frame
    export WINDOWS_FAULTS=1 WINEDEBUG=-all # they would fill the log
    name="exceptions-$bits-without"
    problems=""
    start "$name" "$bits" d3d11 600 || problems+="no frames drawn; "
    finished "$name"
    grep -qa '^faults handled: ' "$WORK/$name.log" || problems+="$(grep -am1 '^faults' "$WORK/$name.log" || echo 'no exceptions'); "
    finish

    name="exceptions-$bits"
    problems=""
    start "$name" "$bits" d3d11 600 ENABLE_VKPOST=1 VKPOST_LOG_LEVEL=info VKPOST_CRASH_GUARD=1 VKPOST_CONFIG="$GRAY" || problems+="no frames drawn; "
    finished "$name"
    grep -qa '^faults handled: ' "$WORK/$name.log" || problems+="$(grep -am1 '^faults' "$WORK/$name.log" || echo 'no exceptions'); "
    finish

    # crashes in vkPost's calls into the driver (tests/fault_test_layer.c, below vkPost), in every place for a few of them
    CRASHES=1
    mkdir -p "$WORK/layers$bits"
    if gcc "-m$bits" -shared -fPIC -O1 -fvisibility=hidden -o "$WORK/layers$bits/fault.so" "$SRC/tests/fault_test_layer.c" -ldl; then
        printf '{"file_format_version": "1.1.2", "layer": {"name": "VK_LAYER_VKPOST_test_fault", "type": "GLOBAL", "library_path": "%s", "api_version": "1.3.0", "implementation_version": "1", "description": "lets calls fail", "functions": {"vkGetInstanceProcAddr": "vkPostTestFault_GetInstanceProcAddr", "vkGetDeviceProcAddr": "vkPostTestFault_GetDeviceProcAddr"}}}\n' \
            "$WORK/layers$bits/fault.so" >"$WORK/layers$bits/fault.json"
        for api in d3d9 d3d11 d3d12; do
            name="crashes-$api-$bits"
            problems=""
            for call in 1 2 10 25 40; do
                rm -rf "$WORK/cache"
                if start "$name" "$bits" "$api" 300 ENABLE_VKPOST=1 VKPOST_LOG_LEVEL=info VKPOST_CRASH_GUARD=1 VKPOST_CONFIG="$GRAY;depthCaptureLive=off" \
                    XDG_CACHE_HOME="$WORK/cache" VK_LAYER_PATH="$WORK/layers$bits" VK_INSTANCE_LAYERS=VK_LAYER_VKPOST_test_fault VKPOST_TEST_FAULT=crash VKPOST_TEST_FAULT_AT="$call"; then
                    colors "$name" "$ORIGINAL_TOP" "$ORIGINAL_BOTTOM"
                else
                    problems+="no frames drawn; "
                fi
                finished "$name"
                grep -qa 'fault layer: crashing' "$WORK/$name.log" || problems+="nothing crashed; "
                grep -qa '^faults handled: ' "$WORK/$name.log" || problems+="$(grep -am1 '^faults' "$WORK/$name.log" || echo 'no exceptions'); "
                grep -q '^it crashed: SIGSEGV' "$WORK/cache/vkPost/crash/dxtest.log" 2>/dev/null || problems+="no crash log; "
                [ -n "$problems" ] && { problems+="(call $call) "; break; }
            done
            finish
        done
    else
        name="crashes-$bits"
        problems="can't build the test layer"
        finish
    fi
    CRASHES=""
    export WINDOWS_FAULTS=0 WINEDEBUG=-all,warn+seh
done

# the same with Wine's X11 driver, as Proton runs games by default
if command -v Xvfb >/dev/null && command -v import >/dev/null; then
    "$PROTON/bin/wineserver" -k 2>/dev/null
    for display in $(seq 90 120); do
        [ -e "/tmp/.X11-unix/X$display" ] && continue
        Xvfb ":$display" -noreset -screen 0 1280x720x24 >/dev/null 2>&1 &
        XVFB_PID=$!
        export DISPLAY=":$display"
        break
    done
    sleep 2
    export WINE_GRAPHICS_DRIVER=x11 WINEDLLOVERRIDES="d3d8,d3d9,d3d10core,d3d11,dxgi,d3d12,d3d12core=n;mscoree,mshtml="
    unset WAYLAND_DISPLAY WINE_USE_EGL WINE_DISABLE_FULLSCREEN_HACK WINE_DISABLE_VULKAN_FULLSCREEN_HACK WINE_MOVE_HACK
    for bits in 64 ${BUILD32_DIR:+32}; do
        for api in d3d9 d3d11 d3d12; do supersampled "x11" "$bits" "$api"; done
        supersampled_desktop "x11" "$bits"
        for api in d3d9 d3d11 opengl; do windowed "x11" "$bits" "$api"; done
        opengl "x11" "$bits"
        opengl_upscaled "x11" "$bits"
        new_desktop
        # the list as it is, without the option
        name="supersampling-off-x11-$bits"
        problems=""
        SIZE=2560x1440 FULLSCREEN=1 start "$name" "$bits" d3d11 60 ENABLE_VKPOST=1 VKPOST_LOG_LEVEL=info LD_PRELOAD="$GL_LIBRARIES" VKPOST_CONFIG="$GRAY" || true
        wait "$APP_PID"
        grep -qa '^display mode: not changed' "$WORK/$name.log" || problems+="the game could choose 2560x1440 on a 1280x720 screen; "
        finish
    done
else
    echo "SKIP  supersampling on X11 (Xvfb or ImageMagick missing)"
fi

echo "$PASSED passed, $FAILED failed"
[ "$FAILED" = 0 ]
