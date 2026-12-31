#!/usr/bin/env bash
# Tests the installed vkPost Flatpak extension inside a Flatpak app: runs vkcube in the app's sandbox on an X server,
# like a game in Flatpak Steam, with whatever Vulkan driver the app has (lavapipe in CI).
# The app must contain vkcube and glxgears and use the freedesktop 26.08 runtime or one based on it (GNOME 51);
# CI makes two such apps from the host's programs.
# Needs DISPLAY, ImageMagick and xwininfo.
#   flatpak/test-in-sandbox.sh <app id>
set -uo pipefail
# a crash in vkPost ends the program here, instead of being caught (tests/run-crash-tests.sh tests that)
export VKPOST_CRASH_GUARD=0

APP="${1:?usage: $0 <id of an installed Flatpak app that contains vkcube>}"
EXT_DIR=/usr/lib/extensions/vulkan/vkPost
WORK="$(mktemp -d)"
PASSED=0
FAILED=0

sandbox() {
    # a fresh sandbox with the X socket; vkPost's own configs are kept out of it unless a test adds them
    # (also when the person running this lets all Flatpak apps use their ~/.config/vkPost: the tests delete it)
    flatpak run --user --socket=x11 --share=ipc --env=DISPLAY="$DISPLAY" --nofilesystem=xdg-config/vkPost \
        --filesystem="$WORK" --command=sh "$APP" -c "$1"
}

pass() { echo "PASS  $1"; PASSED=$((PASSED + 1)); }
fail() { echo "FAIL  $1: $2"; FAILED=$((FAILED + 1)); }

echo "== inside the sandbox"
sandbox "ls $EXT_DIR/share/vulkan/implicit_layer.d /usr/lib/extensions/vulkan/share/vulkan/implicit_layer.d 2>&1;
         echo XDG_DATA_DIRS=\$XDG_DATA_DIRS; echo XDG_CONFIG_DIRS=\$XDG_CONFIG_DIRS; echo XDG_CONFIG_HOME=\$XDG_CONFIG_HOME;
         command -v vkcube; ls /usr/lib/x86_64-linux-gnu/GL/*/vulkan/icd.d/ 2>&1"

# runs a program in the sandbox with extra shell commands before it, saves the log and a screenshot of its window
run_program() {
    local name="$1" setup="$2" program="$3"
    sandbox "$setup; export VKPOST_LOG_LEVEL=info VK_LOADER_DEBUG=error; $program" >"$WORK/$name.log" 2>&1 &
    local pid=$!
    sleep 8
    local wid
    wid="$(xwininfo -root -children | awk '/^ +0x/ { print $1; exit }')"
    if [ -n "$wid" ]; then
        timeout 20 import -window "$wid" "$WORK/$name.png" 2>/dev/null
    fi
    kill "$pid" 2>/dev/null
    wait "$pid" 2>/dev/null
    sleep 1
}

run_cube() {
    run_program "$1" "$2" "ENABLE_VKPOST=1 timeout 25 vkcube --width 200 --height 150"
}

saturation() {
    [ -f "$1" ] && convert "$1" -colorspace HSL -channel G -separate -format '%[fx:mean]' info: || echo none
}

lightness() {
    [ -f "$1" ] && convert "$1" -colorspace Gray -format '%[fx:mean]' info: || echo 0
}

# 1. the layer loads in the sandbox and uses the extension's default config
run_cube default 'rm -rf "$XDG_CONFIG_HOME/vkPost"'
if grep -q "config file: $EXT_DIR/share/vkPost/vkPost.conf" "$WORK/default.log"; then
    pass "layer loads, default config of the extension"
else
    fail "layer loads, default config of the extension" "no 'config file: $EXT_DIR/share/vkPost/vkPost.conf'"
fi

# 2. a config in the app's config folder (~/.var/app/<app id>/config/vkPost) wins over it
run_cube user-config 'mkdir -p "$XDG_CONFIG_HOME/vkPost" && printf "effects = smaa\n" > "$XDG_CONFIG_HOME/vkPost/vkPost.conf"'
if grep -q 'config file: .*/config/vkPost/vkPost.conf' "$WORK/user-config.log" &&
    ! grep -q "config file: $EXT_DIR" "$WORK/user-config.log"; then
    pass "config in the app's config folder"
else
    fail "config in the app's config folder" "not used"
fi

# 3. effects are applied: saturation 0 with the color effect; vkcube's picture is mostly dark, about 0.05 without
run_cube color 'rm -rf "$XDG_CONFIG_HOME/vkPost"; export VKPOST_CONFIG="effects=color;colorSaturation=0"'
run_cube no-effect 'rm -rf "$XDG_CONFIG_HOME/vkPost"; export VKPOST_CONFIG="effects=none"'
gray="$(saturation "$WORK/color.png")"
colored="$(saturation "$WORK/no-effect.png")"
if awk -v g="$gray" -v c="$colored" 'BEGIN { exit !(g != "none" && c != "none" && g < 0.005 && c > 0.02) }'; then
    pass "effects applied in the sandbox (saturation $gray with the color effect, $colored without)"
else
    fail "effects applied in the sandbox" "saturation $gray with the color effect, $colored without"
fi

# 4. without one there, the user's normal config (~/.config/vkPost) is used, when the app can read it
mkdir -p "$WORK/outside/vkPost/apps"
printf 'effects = smaa\n' >"$WORK/outside/vkPost/vkPost.conf"
printf 'effects = fxaa\n' >"$WORK/outside/vkPost/apps/vkcube.conf"
outside="export HOST_XDG_CONFIG_HOME='$WORK/outside'"
run_cube outside-config "rm -rf \"\$XDG_CONFIG_HOME/vkPost\"; $outside"
if grep -q " config file: $WORK/outside/vkPost/vkPost.conf" "$WORK/outside-config.log" &&
    grep -q "app config file: $WORK/outside/vkPost/apps/vkcube.conf" "$WORK/outside-config.log"; then
    pass "the user's config outside of the app's folder"
else
    fail "the user's config outside of the app's folder" "not used"
fi
run_cube both-configs "mkdir -p \"\$XDG_CONFIG_HOME/vkPost\" && printf 'effects = fxaa\n' > \"\$XDG_CONFIG_HOME/vkPost/vkPost.conf\"; $outside"
if grep -q 'config file: .*/config/vkPost/vkPost.conf' "$WORK/both-configs.log" &&
    ! grep -q " config file: $WORK/outside/vkPost/vkPost.conf" "$WORK/both-configs.log"; then
    pass "the app's config wins over it"
else
    fail "the app's config wins over it" "not used"
fi

# the shaders that vkpost shaders has downloaded are found there, too
mkdir -p "$WORK/outside-data/vkPost/shaders/test/Shaders"
cat >"$WORK/outside-data/vkPost/shaders/test/Shaders/Gray.fx" <<'EOF'
texture back : COLOR;
sampler backSampler { Texture = back; };
void vertex(in uint id : SV_VertexID, out float4 position : SV_Position, out float2 at : TEXCOORD)
{
    at       = float2(id == 2 ? 2.0 : 0.0, id == 1 ? 2.0 : 0.0);
    position = float4(at * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}
float4 gray(float4 position : SV_Position, float2 at : TEXCOORD) : SV_Target
{
    return float4(dot(tex2D(backSampler, at).rgb, 0.3333).xxx, 1.0);
}
technique Gray { pass { VertexShader = vertex; PixelShader = gray; } }
EOF
run_cube outside-shader "rm -rf \"\$XDG_CONFIG_HOME/vkPost\"; export HOST_XDG_DATA_HOME='$WORK/outside-data' VKPOST_CONFIG='effects=gray;gray=Gray.fx'"
gray="$(saturation "$WORK/outside-shader.png")"
if awk -v g="$gray" -v l="$(lightness "$WORK/outside-shader.png")" 'BEGIN { exit !(g != "none" && g < 0.01 && l > 0.005) }'; then
    pass "a shader from the user's data folder outside of the app's (saturation $gray)"
else
    fail "a shader from the user's data folder outside of the app's" "saturation $gray, $(grep -m2 -i 'gray\|error' "$WORK/outside-shader.log")"
fi

# 5. the vkpost command: Vulkan and OpenGL programs, the OpenGL library is loaded into them
gray_config='rm -rf "$XDG_CONFIG_HOME/vkPost"; export VKPOST_CONFIG="effects=color;colorSaturation=0"'
run_program command-vulkan "$gray_config" "timeout 25 $EXT_DIR/bin/vkpost vkcube --width 200 --height 150"
run_program command-opengl "$gray_config" "timeout 25 $EXT_DIR/bin/vkpost glxgears -geometry 200x150"
run_program opengl-without "$gray_config" "timeout 25 glxgears -geometry 200x150"
for api in vulkan opengl; do
    reference="$([ $api = vulkan ] && echo no-effect || echo opengl-without)"
    gray="$(saturation "$WORK/command-$api.png")"
    colored="$(saturation "$WORK/$reference.png")"
    if grep -q 'cannot be preloaded' "$WORK/command-$api.log"; then
        fail "the vkpost command, $api" "$(grep -m1 'cannot be preloaded' "$WORK/command-$api.log")"
    elif awk -v g="$gray" -v c="$colored" -v l="$(lightness "$WORK/command-$api.png")" -v r="$(lightness "$WORK/$reference.png")" \
        'BEGIN { exit !(g != "none" && c != "none" && g < 0.005 && c > 0.02 && l > r * 0.5) }'; then
        pass "the vkpost command, $api (saturation $gray with it, $colored without)"
    else
        fail "the vkpost command, $api" "saturation $gray with it, $colored without"
    fi
done

# 6. its other commands start too
sandbox "$EXT_DIR/bin/vkpost --version" >"$WORK/version.log" 2>&1
if grep -qE '[0-9]+\.[0-9]+\.[0-9]+' "$WORK/version.log"; then
    pass "vkpost --version: $(head -n1 "$WORK/version.log")"
else
    fail "vkpost --version" "$(head -n3 "$WORK/version.log")"
fi

for log in "$WORK"/*.log; do
    if grep -qiE 'vkPost (error|warn)|could not|ERROR' "$log"; then
        echo "--- $(basename "$log")"
        grep -iE 'vkPost|error' "$log" | head -20
    fi
done
if [ "$FAILED" -gt 0 ]; then
    for log in "$WORK"/*.log; do echo "=== $(basename "$log")"; head -40 "$log"; done
fi

echo
echo "$PASSED passed, $FAILED failed"
[ "$FAILED" -eq 0 ]
