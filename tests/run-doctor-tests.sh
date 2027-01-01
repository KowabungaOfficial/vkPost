#!/usr/bin/env bash
# Tests of `vkpost doctor` (src/vkpost.in) in a home folder of their own: installations that are fine or broken, games that
# ran with vkPost, that failed and that never had it, a Steam library with launch options, and the report.
#
#   tests/run-doctor-tests.sh <build folder>
#
# Needs vkcube, vulkaninfo and a Vulkan driver (lavapipe), and Xvfb if there is no display. DOCTOR_SHELLS: the shells to
# run it with (default: those of sh, dash, bash and busybox that are there).
set -uo pipefail

BUILD_DIR="$(realpath "${1:?usage: $0 <build folder>}")"
VKPOST="$BUILD_DIR/src/vkpost"
[ -f "$VKPOST" ] || { echo "no $VKPOST, the OpenGL version isn't built"; exit 1; }

WORK="$(mktemp -d /tmp/vkpost-doctor-tests-XXXXXX)"
XVFB_PID=""
PASSED=0
FAILED=0
cleanup() {
    [ -n "$XVFB_PID" ] && kill "$XVFB_PID" 2>/dev/null
    if [ "$FAILED" = 0 ]; then rm -rf "$WORK"; else echo "the last outputs are in $WORK (kept)"; fi
}
trap cleanup EXIT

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
unset WAYLAND_DISPLAY ENABLE_VKPOST DISABLE_VKPOST VKPOST_CONFIG VKPOST_CONFIG_FILE VK_LOADER_LAYERS_DISABLE ENABLE_VKBASALT NO_COLOR

# a user name and a home folder that must not be in a report
HOME_NAME="secretname"
export HOME="$WORK/home/$HOME_NAME"
mkdir -p "$HOME"
export XDG_DATA_HOME="$HOME/.local/share" XDG_CONFIG_HOME="$HOME/.config" XDG_CACHE_HOME="$HOME/.cache"
# nothing of this computer's but its Vulkan drivers
VK_DRIVER_FILES="${VK_DRIVER_FILES:-$(find /usr/share/vulkan/icd.d /etc/vulkan/icd.d -name '*.json' 2>/dev/null | paste -sd:)}"
export VK_DRIVER_FILES
export XDG_DATA_DIRS="$WORK/none" XDG_CONFIG_DIRS="$WORK/none"
LAYERS="$XDG_DATA_HOME/vulkan/implicit_layer.d"
RUN_SHELL="sh"

# manifest <name> <library>
manifest() {
    mkdir -p "$LAYERS"
    sed "s|\"library_path\": \"[^\"]*\"|\"library_path\": \"$2\"|" "$BUILD_DIR/config/vkPost.json" >"$LAYERS/$1.json"
}
# doctor <arguments...>: its output in $out, how it ended in $code
doctor() {
    # shellcheck disable=SC2086 # "busybox sh"
    out="$(VKPOST_GL_LIBRARY="$BUILD_DIR/src/libvkpost-gl.so" $RUN_SHELL "$VKPOST" doctor "$@" 2>&1)"
    code=$?
    printf '%s\n' "$out" >"$WORK/last.txt"
}
# says <text>, silent <text>: what the output has to have, and must not have
says() { case "$out" in *"$1"*) ;; *) problems+="doesn't say \"$1\"; " ;; esac; }
silent() { case "$out" in *"$1"*) problems+="says \"$1\"; " ;; esac; }
ends() { [ "$code" = "$1" ] || problems+="ended with $code instead of $1; "; }
check() {
    if [ -z "$problems" ]; then
        echo "PASS  $1"
        PASSED=$((PASSED + 1))
    else
        echo "FAIL  $1: $problems"
        FAILED=$((FAILED + 1))
        sed 's/^/    /' "$WORK/last.txt"
        cp "$WORK/last.txt" "$WORK/$1.txt"
    fi
    problems=""
}
problems=""
run_cube() { ENABLE_VKPOST=1 timeout 60 vkcube --c 20 >"$WORK/cube.log" 2>&1; }

echo "== the installation"
doctor
says "the Vulkan layer isn't installed"
says "vkPost hasn't loaded into a game yet"
ends 1
check nothing-installed

manifest vkPost.x86_64 "$BUILD_DIR/src/libvkpost.so"
doctor
version="$(sh "$VKPOST" --version | cut -d' ' -f2)"
says "Vulkan layer for 64-bit games, $version: $BUILD_DIR/src/libvkpost.so"
says "the Vulkan loader finds vkPost"
says "OpenGL library for 64-bit games"
[ "$(uname -m)" = x86_64 ] && says "no 32-bit vkPost"
silent "[bad]"
ends 0
check installed

manifest vkPost.old "$WORK/gone/libvkpost.so"
doctor
says "names a library that isn't there: $WORK/gone/libvkpost.so"
ends 1
check library-gone
rm -f "$LAYERS/vkPost.old.json"

cp "$BUILD_DIR/src/libvkpost.so" "$WORK/libvkpost-second.so"
manifest vkPost.x86_65 "$WORK/libvkpost-second.so"
doctor
says "a second vkPost for 64-bit games: $WORK/libvkpost-second.so"
check two-installations
rm -f "$LAYERS/vkPost.x86_65.json" "$WORK/libvkpost-second.so"

export DISABLE_VKPOST=1
doctor
says "DISABLE_VKPOST is set"
ends 1
unset DISABLE_VKPOST
VK_LOADER_LAYERS_DISABLE='~implicit~' doctor
says "VK_LOADER_LAYERS_DISABLE=~implicit~ turns vkPost off"
check turned-off

echo "== the config"
mkdir -p "$XDG_CONFIG_HOME/vkPost/apps"
cat >"$XDG_CONFIG_HOME/vkPost/vkPost.conf" <<'CONF'
effects = cas:mine:nowhere
mine = /nowhere/Mine.fx
[night]
effects = smaa:~gone
~gone = ~/shaders/Gone.fx
CONF
touch "$XDG_CONFIG_HOME/vkPost/apps/SomeGame.conf"
doctor
says "$XDG_CONFIG_HOME/vkPost/vkPost.conf"
says "the effect mine needs a file that isn't there: /nowhere/Mine.fx"
says "the effect nowhere is no built-in one"
says "of the preset night needs a file that isn't there: $HOME/shaders/Gone.fx"
says "games with settings of their own: SomeGame"
silent "the effect cas"
silent "the effect smaa"
check config

echo "== games"
printf 'effects = cas:color\n' >"$XDG_CONFIG_HOME/vkPost/vkPost.conf"
run_cube
doctor
says "vkcube: vkPost $version loaded into it just now (64-bit, Vulkan)"
says "effects: cas, color"
says "window 500x500 X11, on "
ends 0
doctor vkcube
says "vkcube: vkPost $version loaded into it just now"
check game

printf 'effects = cas:broken\nbroken = /nowhere/Broken.fx\n' >"$XDG_CONFIG_HOME/vkPost/vkPost.conf"
run_cube
doctor VKCUBE
says "failed: broken: "
ends 1
check game-with-errors

# settings that do nothing: a name that is none, a value that it can't have
printf 'effects = cas\ncasSharpnes = 0.9\nosdPosition = middle\n' >"$XDG_CONFIG_HOME/vkPost/vkPost.conf"
run_cube
doctor vkcube
says "settings that do nothing:"
says "casSharpnes isn't a setting, casSharpness is"
says "osdPosition = middle: it is top-left, top-right, bottom-left or bottom-right"
says "[warn]"
check wrong-settings

printf 'effects = cas\nbypassApps = vkcube\n' >"$XDG_CONFIG_HOME/vkPost/vkPost.conf"
run_cube
doctor vkcube
says "it's left alone: bypass or bypassApps"
check game-bypassed

printf 'effects = none\n' >"$XDG_CONFIG_HOME/vkPost/vkPost.conf"
run_cube
doctor vkcube
says "the config has no effects"
check game-without-effects

if [ -x "$BUILD_DIR/tests/vkpost-gl-test-app" ]; then
    printf 'effects = cas\n' >"$XDG_CONFIG_HOME/vkPost/vkPost.conf"
    LD_PRELOAD="$BUILD_DIR/src/libvkpost-gl.so" timeout 60 "$BUILD_DIR/tests/vkpost-gl-test-app" --frames 20 >/dev/null 2>&1
    doctor vkpost-gl-test-app
    says "(64-bit, OpenGL)"
    says "window 320x240"
    says "effects: cas"
    check game-opengl
fi

if [ -f "$BUILD_DIR/tests/libvkpost-test-fault-layer.so" ]; then
    mkdir -p "$WORK/layers"
    printf '{"file_format_version": "1.1.2", "layer": {"name": "VK_LAYER_VKPOST_test_fault", "type": "GLOBAL", "library_path": "%s", "api_version": "1.3.0", "implementation_version": "1", "description": "crashes", "functions": {"vkGetInstanceProcAddr": "vkPostTestFault_GetInstanceProcAddr", "vkGetDeviceProcAddr": "vkPostTestFault_GetDeviceProcAddr"}}}\n' \
        "$BUILD_DIR/tests/libvkpost-test-fault-layer.so" >"$WORK/layers/fault.json"
    VK_LAYER_PATH="$WORK/layers" VK_INSTANCE_LAYERS=VK_LAYER_VKPOST_test_fault VKPOST_TEST_FAULT=crash VKPOST_TEST_FAULT_AT=40 run_cube
    doctor vkcube
    says "vkPost failed in vkcube and turned itself off"
    says "it crashed: SIGSEGV"
    says "the crash log: $XDG_CACHE_HOME/vkPost/crash/vkcube.log"
    doctor vkcube --report
    says "vkPost crash log of vkcube"
    says "Code on the stack"
    silent "$HOME_NAME"
    check crash
    rm -rf "$XDG_CACHE_HOME/vkPost/crash"
fi

doctor --report
case "$out" in '```'*'```'*) ;; *) problems+="the report isn't in a code block; " ;; esac
says "vkpost $version"
says "Linux $(uname -r)"
# shellcheck disable=SC2088 # as it is, the home folder isn't in a report
says '~/.config/vkPost/vkPost.conf'
silent "$HOME_NAME"
silent "$(printf '\033')"
check report

echo "== Steam"
STEAM="$HOME/.local/share/Steam"
mkdir -p "$STEAM/steamapps" "$WORK/library 2/steamapps" "$STEAM/userdata/123/config"
printf '"libraryfolders"\n{\n\t"0"\n\t{\n\t\t"path"\t\t"%s"\n\t}\n\t"1"\n\t{\n\t\t"path"\t\t"%s"\n\t}\n}\n' "$STEAM" "$WORK/library 2" >"$STEAM/steamapps/libraryfolders.vdf"
game() { printf '"AppState"\n{\n\t"appid"\t\t"%s"\n\t"name"\t\t"%s"\n}\n' "$1" "$2" >"$3/steamapps/appmanifest_$1.acf"; }
game 100 "The Good Game" "$STEAM"
game 200 "Plain Game" "$WORK/library 2"
game 300 "Half: a Game (2026)" "$WORK/library 2"
game 400 "Quoted" "$STEAM"
game 500 "Never Set" "$STEAM"
cat >"$STEAM/userdata/123/config/localconfig.vdf" <<'VDF'
"UserLocalConfigStore"
{
	"Software"
	{
		"Valve"
		{
			"Steam"
			{
				"apps"
				{
					"100"
					{
						"LastPlayed"		"1700000000"
						"LaunchOptions"		"PROTON_LOG=1 vkpost %command% -novid"
					}
					"200"
					{
						"LaunchOptions"		"mangohud %command%"
					}
					"300"
					{
						"LaunchOptions"		"vkpost"
					}
					"400"
					{
						"LaunchOptions"		"NAME=\"a b\" %command%"
					}
					"500"
					{
						"cloud"
						{
							"LaunchOptions"		"not this one"
						}
					}
				}
			}
		}
	}
}
VDF
doctor "the good"
says "(The Good Game on Steam)"
says "[ok]   Steam's launch options of The Good Game: PROTON_LOG=1 vkpost %command% -novid"
doctor "plain game"
says "don't have vkpost in them: mangohud %command%"
says "set them to: mangohud vkpost %command%"
doctor "half: a game (2026)"
says "start no game: vkpost"
doctor 400
says 'set them to: NAME="a b" vkpost %command%'
doctor "never set"
says "set them to: vkpost %command%"
silent "not this one"
check steam-launch-options

# a game that ran, found by its name on Steam: the record has Steam's number
printf 'effects = cas\n' >"$XDG_CONFIG_HOME/vkPost/vkPost.conf"
SteamAppId=100 run_cube
doctor "The Good Game"
says "vkcube: vkPost $version loaded into it just now"
says "[ok]   Steam's launch options of The Good Game"
silent "never loaded"
check steam-game-that-ran

doctor "no such game"
says "vkPost never loaded into a game called no such game"
says "games vkPost did load into, by the names it knows them by: vkcube"
check unknown-game

# names that are more than letters to the shell and to sed
for name in '$(touch '"$WORK"'/oops)' '`id`' 'a|b/c&d' '*' "it's"; do
    doctor "$name" >/dev/null
    says "never loaded into a game called $name"
done
[ -e "$WORK/oops" ] && problems+="ran the game's name as a command; "
check odd-names

echo "== shells"
sh "$VKPOST" doctor --report >"$WORK/report-sh.txt" 2>/dev/null
for shell in ${DOCTOR_SHELLS:-dash bash "busybox sh"}; do
    command -v "${shell%% *}" >/dev/null 2>&1 || continue
    RUN_SHELL="$shell"
    [ "$shell" = busybox ] && RUN_SHELL="busybox sh"
    [ "$shell" = sh ] && continue
    doctor --report
    says "vkpost $version"
    says "vkcube: vkPost $version loaded into it"
    silent "not found"
    silent "syntax error"
    check "shell-$shell"
done

echo "$PASSED passed, $FAILED failed"
[ "$FAILED" = 0 ]
