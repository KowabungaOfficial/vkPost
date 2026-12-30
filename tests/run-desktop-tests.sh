#!/usr/bin/env bash
# Tests of `vkpost desktop`: the shaders it writes for each desktop compile (glslangValidator), it drives each desktop's
# tools as they expect (stand-ins that record their arguments), and on X11 with picom (if installed) the screen really
# changes: an achromatopsia simulation makes a vkcube window gray, and it is colored again after `vkpost desktop off`.
#
# usage: tests/run-desktop-tests.sh [build-dir]
# needs: glslangValidator; optional: node (syntax of the KWin and GNOME scripts), picom, Xvfb, vkcube, xwd, python3

set -u

SRC_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="$(cd "${1:-$SRC_DIR/build}" && pwd)"
VKPOST="$BUILD_DIR/src/vkpost"
[ -f "$VKPOST" ] || { echo "vkpost not found in $BUILD_DIR/src, build first" >&2; exit 2; }

WORK="$(mktemp -d /tmp/vkpost-desktop-XXXXXX)"
XVFB_PID=""
cleanup() {
    [ -n "$XVFB_PID" ] && kill "$XVFB_PID" 2>/dev/null
    pkill -f "$WORK" 2>/dev/null
    rm -rf "$WORK"
}
trap cleanup EXIT

PASSED=0
FAILED=0
pass() { echo "PASS  $1"; PASSED=$((PASSED + 1)); }
fail() { echo "FAIL  $1: $2"; FAILED=$((FAILED + 1)); }

# stand-ins for the desktops' tools: they record how they were called; KWin and GNOME Shell say the versions of
# FAKE_KWIN_VERSION and FAKE_GNOME_VERSION
mkdir -p "$WORK/bin"
for tool in hyprctl dbus-send kwriteconfig6 gnome-extensions; do
    printf '#!/bin/sh\necho "%s $*" >>"%s/calls.log"\n' "$tool" "$WORK" >"$WORK/bin/$tool"
    chmod +x "$WORK/bin/$tool"
done
cat >>"$WORK/bin/dbus-send" <<'STANDIN'
case "$*" in
    *supportInformation*)
        [ -n "${FAKE_KWIN_VERSION:-}" ] && printf 'method return\n   string "Version\n=======\nKWin version: %s\nQt Version: 6.10.1\n"\n' "$FAKE_KWIN_VERSION"
        ;;
esac
exit 0
STANDIN
printf '#!/bin/sh\n[ -n "${FAKE_GNOME_VERSION:-}" ] && echo "GNOME Shell $FAKE_GNOME_VERSION"\nexit 0\n' >"$WORK/bin/gnome-shell"
# Hyprland has a screen shader of the user's own (FAKE_HYPR_SHADER)
cat >>"$WORK/bin/hyprctl" <<'STANDIN'
[ "$1" = getoption ] && [ -n "${FAKE_HYPR_SHADER:-}" ] && printf 'str: %s\nset: true\n' "$FAKE_HYPR_SHADER"
exit 0
STANDIN
chmod +x "$WORK/bin/gnome-shell"

export HOME="$WORK/home" XDG_CONFIG_HOME="$WORK/home/.config" XDG_DATA_HOME="$WORK/home/.local/share"
mkdir -p "$HOME"
CONF="$WORK/vkPost.conf"
printf 'effects = cas\ndesktopEffects = color:colorblind:vignette\ncolorSaturation = 1.3\ndesktop.colorSaturation = 0.7  # the desktop only\n[warm]\ndesktopEffects = color\n' >"$CONF"
DESKTOP="$XDG_CONFIG_HOME/vkPost/desktop"

# desktop <env...> -- <arguments>: runs vkpost desktop with the stand-ins
desktop() {
    env PATH="$WORK/bin:$PATH" VKPOST_CONFIG_FILE="$CONF" HYPRLAND_INSTANCE_SIGNATURE= XDG_CURRENT_DESKTOP= WAYLAND_DISPLAY= "$@"
}

compiles() { # <name> <file>
    if glslangValidator "$2" >"$WORK/glslang.log" 2>&1; then pass "$1 shader compiles"; else fail "$1 shader compiles" "$(tail -3 "$WORK/glslang.log")"; fi
}

echo "== Hyprland"
: >"$WORK/calls.log"
out=$(desktop HYPRLAND_INSTANCE_SIGNATURE=test sh "$VKPOST" desktop on 2>&1)
HYPR_SHADER=$(awk '/screen_shader/ { print $NF }' "$WORK/calls.log" | tail -n1)
[ -f "$HYPR_SHADER" ] && [ "$(ls "$DESKTOP"/hyprland*.frag | wc -l)" -eq 1 ] && pass "hyprland sets the screen shader" || fail "hyprland sets the screen shader" "$out"
cp "$HYPR_SHADER" "$WORK/hyprland.frag"
compiles hyprland "$WORK/hyprland.frag"
# again: a new file (Hyprland reads it when the option changes), the old one is gone
sleep 1.1
desktop HYPRLAND_INSTANCE_SIGNATURE=test sh "$VKPOST" desktop on >/dev/null 2>&1
AGAIN=$(awk '/screen_shader/ { print $NF }' "$WORK/calls.log" | tail -n1)
[ "$AGAIN" != "$HYPR_SHADER" ] && [ -f "$AGAIN" ] && [ ! -e "$HYPR_SHADER" ] && pass "hyprland: on again loads the shader again" || fail "hyprland on again" "$AGAIN"
grep -q "saturation  = 0.700000" "$WORK/hyprland.frag" && grep -q "vkpostVignette(c, position, aspect)" "$WORK/hyprland.frag" &&
    pass "hyprland: desktop.KEY wins, effects in order, sections left out" || fail "hyprland settings" "$(grep -n 'saturation  =\|c = vkpost' "$WORK/hyprland.frag")"
desktop HYPRLAND_INSTANCE_SIGNATURE=test sh "$VKPOST" desktop status | grep -q "on (hyprland)" && pass "hyprland status" || fail "hyprland status" ""
desktop HYPRLAND_INSTANCE_SIGNATURE=test sh "$VKPOST" desktop off >/dev/null
tail -n1 "$WORK/calls.log" | grep -q 'screen_shader \[\[EMPTY\]\]' && pass "hyprland off" || fail "hyprland off" "$(tail -n1 "$WORK/calls.log")"
# a screen shader of the user's own comes back
desktop HYPRLAND_INSTANCE_SIGNATURE=test FAKE_HYPR_SHADER=/home/me/.config/hypr/bluelight.frag sh "$VKPOST" desktop on >/dev/null 2>&1
desktop HYPRLAND_INSTANCE_SIGNATURE=test sh "$VKPOST" desktop off >/dev/null
tail -n1 "$WORK/calls.log" | grep -q 'screen_shader /home/me/.config/hypr/bluelight.frag' && [ -z "$(ls "$DESKTOP"/hyprland* 2>/dev/null)" ] &&
    pass "hyprland off brings the user's own shader back" || fail "hyprland user's shader" "$(tail -n1 "$WORK/calls.log")"

echo "== KDE Plasma"
: >"$WORK/calls.log"
out=$(desktop XDG_CURRENT_DESKTOP=KDE FAKE_KWIN_VERSION=6.5.4 sh "$VKPOST" desktop on 2>&1)
PACKAGE="$XDG_DATA_HOME/kwin/effects/vkpost_desktop"
grep -q "kwriteconfig6 --file kwinrc --group Plugins --key vkpost_desktopEnabled true" "$WORK/calls.log" &&
    grep -q "org.kde.kwin.Effects.loadEffect string:vkpost_desktop" "$WORK/calls.log" && pass "kde loads the KWin effect" || fail "kde loads the KWin effect" "$out"
echo "$out" | grep -q "vignette needs the whole screen" && pass "kde leaves the vignette out (per window)" || fail "kde vignette" "$out"
# Plasma 6.2 and newer: colors through KWin's color management (a stand-in for its colormanagement.glsl)
grep -q '#include "colormanagement.glsl"' "$PACKAGE/contents/shaders/vkpost.frag" && pass "kde: color managed shader for a current Plasma" || fail "kde color managed" ""
sed 's|#include "colormanagement.glsl"|uniform float destinationReferenceLuminance;\nvec4 sourceEncodingToNitsInDestinationColorspace(vec4 c) { return c; }\nvec4 nitsToDestinationEncoding(vec4 c) { return c; }|' \
    "$PACKAGE/contents/shaders/vkpost.frag" >"$WORK/kwin.frag"
compiles kde "$WORK/kwin.frag"
# KWin before 6.2, and Plasma 5: the plain shader
for older in "FAKE_KWIN_VERSION=6.1.5" "FAKE_KWIN_VERSION= KDE_SESSION_VERSION=5"; do
    desktop XDG_CURRENT_DESKTOP=KDE $older sh "$VKPOST" desktop on >/dev/null 2>&1
    if grep -q 'colormanagement' "$PACKAGE/contents/shaders/vkpost.frag"; then
        fail "kde: plain shader ($older)" ""
    else
        cp "$PACKAGE/contents/shaders/vkpost.frag" "$WORK/kwin-plain.frag"
        compiles "kde ($older)" "$WORK/kwin-plain.frag"
    fi
done
python3 -c "import json, sys; json.load(open(sys.argv[1]))" "$PACKAGE/metadata.json" && pass "kde metadata" || fail "kde metadata" ""
if command -v node >/dev/null; then
    node --check "$PACKAGE/contents/code/main.js" && pass "kde script syntax" || fail "kde script syntax" ""
fi
desktop XDG_CURRENT_DESKTOP=KDE sh "$VKPOST" desktop off >/dev/null
grep -q "unloadEffect string:vkpost_desktop" "$WORK/calls.log" && grep -q "vkpost_desktopEnabled false" "$WORK/calls.log" && pass "kde off" || fail "kde off" ""

echo "== GNOME"
: >"$WORK/calls.log"
out=$(desktop XDG_CURRENT_DESKTOP=ubuntu:GNOME sh "$VKPOST" desktop on 2>&1)
EXTENSION="$XDG_DATA_HOME/gnome-shell/extensions/vkpost-desktop@kowabungaofficial.github.io"
grep -q "gnome-extensions enable vkpost-desktop@kowabungaofficial.github.io" "$WORK/calls.log" && pass "gnome enables the extension" || fail "gnome enables the extension" "$out"
# Cogl declares these; the extension makes a whole shader of the file (GNOME 45 to 50) or a snippet after the texture
# lookup (GNOME 51 and newer)
{
    printf '#version 140\nin vec4 cogl_tex_coord_in[1];\nout vec4 cogl_color_out;\n#define texture2D texture\nuniform sampler2D tex;\n'
    cat "$DESKTOP/gnome.glsl"
    printf '\nvoid main()\n{\n    vec2 position = cogl_tex_coord_in[0].st;\n    cogl_color_out = vkpostDesktop(texture2D(tex, position), position, aspect);\n}\n'
} >"$WORK/gnome.frag"
compiles "gnome (shader)" "$WORK/gnome.frag"
{
    printf '#version 140\nin vec4 cogl_tex_coord_in[1];\nout vec4 cogl_color_out;\nuniform sampler2D cogl_sampler0;\n'
    cat "$DESKTOP/gnome.glsl"
    printf '\nvoid main()\n{\n    cogl_color_out = texture(cogl_sampler0, cogl_tex_coord_in[0].st);\n'
    printf '    cogl_color_out = vkpostDesktop(cogl_color_out, cogl_tex_coord_in[0].st, aspect);\n}\n'
} >"$WORK/gnome-snippet.frag"
compiles "gnome (snippet)" "$WORK/gnome-snippet.frag"
grep -q 'new_with_snippet' "$EXTENSION/extension.js" && grep -q '"52"' "$EXTENSION/metadata.json" && pass "gnome: GNOME 51's snippets and newer versions" || fail "gnome versions" ""
desktop XDG_CURRENT_DESKTOP=GNOME FAKE_GNOME_VERSION=53.1 sh "$VKPOST" desktop on >/dev/null 2>&1
grep -q '"53"' "$EXTENSION/metadata.json" && pass "gnome: the running version is in the metadata" || fail "gnome running version" "$(cat "$EXTENSION/metadata.json")"
python3 -c "import json, sys; json.load(open(sys.argv[1]))" "$EXTENSION/metadata.json" && pass "gnome metadata" || fail "gnome metadata" ""
if command -v node >/dev/null; then
    cp "$EXTENSION/extension.js" "$WORK/extension.mjs"
    node --check "$WORK/extension.mjs" && pass "gnome extension syntax" || fail "gnome extension syntax" ""
fi
desktop XDG_CURRENT_DESKTOP=ubuntu:GNOME sh "$VKPOST" desktop off >/dev/null
grep -q "gnome-extensions disable" "$WORK/calls.log" && [ ! -s "$DESKTOP/gnome.glsl" ] && pass "gnome off" || fail "gnome off" ""

echo "== settings that don't work on the desktop"
printf 'desktopEffects = cas:smaa\n' >"$WORK/none.conf"
out=$(env PATH="$WORK/bin:$PATH" VKPOST_CONFIG_FILE="$WORK/none.conf" HYPRLAND_INSTANCE_SIGNATURE=test sh "$VKPOST" desktop on 2>&1)
[ $? -ne 0 ] && echo "$out" | grep -q "cas isn't an effect for the desktop" && pass "no desktop effects: an error" || fail "no desktop effects" "$out"
out=$(sh "$VKPOST" desktop on --backend sway 2>&1)
echo "$out" | grep -q "unknown backend" && pass "unknown backend" || fail "unknown backend" "$out"

echo "== X11 with picom (the screen itself)"
if command -v picom >/dev/null && command -v Xvfb >/dev/null && command -v vkcube >/dev/null && command -v xwd >/dev/null; then
    for n in $(seq 80 89); do
        if [ ! -e "/tmp/.X11-unix/X$n" ]; then
            Xvfb ":$n" -noreset -screen 0 400x300x24 >/dev/null 2>&1 &
            XVFB_PID=$!
            export DISPLAY=":$n"
            sleep 2
            break
        fi
    done
    colored() { # percent of pixels with color in an xwd dump
        python3 - "$1" <<'EOF'
import struct, sys
data = open(sys.argv[1], 'rb').read()
f = struct.unpack('>25I', data[:100])
hs, w, h, bo, bpl, nc = f[0], f[4], f[5], f[7], f[12], f[19]
off, order = hs + nc * 12, '<' if f[7] == 0 else '>'
total = colored = 0
for y in range(0, h, 3):
    for x in range(0, w, 3):
        (v,) = struct.unpack(order + 'I', data[off + y * bpl + x * 4: off + y * bpl + x * 4 + 4])
        r, g, b = (v >> 16) & 255, (v >> 8) & 255, v & 255
        total += 1
        colored += max(r, g, b) - min(r, g, b) > 12
print(int(1000 * colored / total))
EOF
    }
    printf 'desktopEffects = colorblind\ncolorblindType = achromatopsia\ncolorblindMode = simulate\n' >"$WORK/gray.conf"
    env -u ENABLE_VKPOST vkcube >/dev/null 2>&1 &
    CUBE=$!
    sleep 2
    xwd -root -silent >"$WORK/before.xwd"
    env PATH="$PATH" VKPOST_CONFIG_FILE="$WORK/gray.conf" XDG_SESSION_TYPE=x11 HYPRLAND_INSTANCE_SIGNATURE= XDG_CURRENT_DESKTOP= WAYLAND_DISPLAY= sh "$VKPOST" desktop on >"$WORK/x11.log" 2>&1
    sleep 2
    xwd -root -silent >"$WORK/on.xwd"
    env XDG_SESSION_TYPE=x11 sh "$VKPOST" desktop off >>"$WORK/x11.log" 2>&1
    sleep 1.5
    xwd -root -silent >"$WORK/off.xwd"
    kill "$CUBE" 2>/dev/null
    before=$(colored "$WORK/before.xwd") on=$(colored "$WORK/on.xwd") off=$(colored "$WORK/off.xwd")
    if [ "$before" -gt 10 ] && [ "$on" -lt 2 ] && [ "$off" -gt 10 ]; then
        pass "x11: picom makes the screen gray and stops"
    else
        fail "x11: picom" "colored pixels (per mille) before $before, on $on, off $off; $(tr '\n' ' ' <"$WORK/x11.log")"
    fi
else
    echo "SKIP  x11 with picom (picom, Xvfb, vkcube or xwd (x11-apps) missing)"
fi

echo
echo "$PASSED passed, $FAILED failed"
[ "$FAILED" -eq 0 ]
