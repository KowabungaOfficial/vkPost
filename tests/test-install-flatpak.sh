#!/usr/bin/env bash
# Tests install-flatpak.sh with Flatpak apps that are installed for the user and contain vkcube: afterwards plain vkpost
# works in them, with the user's config and the settings for one game, a second run changes nothing, and --uninstall leaves
# what the user has set up. Made for CI: it also sets up the launchers of the computer it runs on.
# Needs a display.
#
# usage: tests/test-install-flatpak.sh <bundle> <app id> [<app id>...]
set -uo pipefail

BUNDLE="$(realpath "${1:?usage: $0 <bundle> <app id>...}")"
shift
[ $# -gt 0 ] || { echo "no app to test with" >&2; exit 1; }
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
OVERRIDES="${FLATPAK_USER_DIR:-${XDG_DATA_HOME:-$HOME/.local/share}/flatpak}/overrides"
CONFIG="${XDG_CONFIG_HOME:-$HOME/.config}/vkPost"
COMMAND_DIR=/usr/lib/extensions/vulkan/vkPost/bin
WORK="$(mktemp -d)"
PASSED=0
FAILED=0
export VKPOST_FLATPAK_BUNDLE="$BUNDLE"

pass() { echo "PASS  $1"; PASSED=$((PASSED + 1)); }
fail() { echo "FAIL  $1: $2"; FAILED=$((FAILED + 1)); }
check() { if [ "$2" = "$3" ]; then pass "$1"; else fail "$1" "\"$2\" instead of \"$3\""; fi; }
inside() { flatpak run --command=sh "$1" -c "$2" 2>&1; }
installer() { bash "$HERE/install-flatpak.sh" "$@" >"$WORK/installer.log" 2>&1 || { cat "$WORK/installer.log"; fail "install-flatpak.sh $*" "exit code"; }; }
path_of() { flatpak override --user --show "$1" | sed -n 's/^PATH=//p'; }

[ ! -e "$CONFIG" ] || { echo "there's a config in $CONFIG, which this test would change" >&2; exit 1; }
mkdir -p "$CONFIG/apps"
echo 'effects = smaa' >"$CONFIG/vkPost.conf"
echo 'effects = fxaa' >"$CONFIG/apps/vkcube.conf"

for app in "$@"; do
    echo "== $app"
    own="$HOME/.var/app/$app/config/vkPost"
    rm -rf "${own:?}"
    flatpak override --user --reset "$app"
    case "$(inside "$app" 'vkpost --version')" in
        *"not found"*) pass "vkpost isn't there before" ;;
        *) fail "vkpost isn't there before" "it is" ;;
    esac

    installer "$app"
    grep -q "^  $app\$" "$WORK/installer.log" || fail "the installer names the app" "$(cat "$WORK/installer.log")"
    version="$(sed -n "s/^ *version: '\([^']*\)'.*/\1/p" "$HERE/meson.build" | head -n1)"
    check "vkpost works" "$(inside "$app" 'vkpost --version')" "vkpost $version"
    # (a program that shows nothing: the config is read when Vulkan starts)
    inside "$app" 'export VKPOST_LOG_LEVEL=info; timeout 20 vkpost vkcube --c 3 --width 100 --height 100' >"$WORK/cube.log"
    if grep -q ' config file: .*vkPost/vkPost.conf' "$WORK/cube.log" && ! grep -q "config file: /usr" "$WORK/cube.log" &&
        grep -q 'app config file: .*vkPost/apps/vkcube.conf' "$WORK/cube.log"; then
        pass "the user's config and the one for this game"
    else
        fail "the user's config and the one for this game" "$(grep 'config' "$WORK/cube.log")"
    fi

    cp "$OVERRIDES/$app" "$WORK/first"
    installer "$app"
    check "a second time changes nothing" "$(cat "$OVERRIDES/$app")" "$(cat "$WORK/first")"

    # the user's own settings: a folder in PATH, a variable, a permission
    flatpak override --user --env="PATH=/app/bin:/usr/bin:/mine" --env=MINE=1 --filesystem=/mnt "$app"
    installer "$app"
    case "$(path_of "$app")" in
        "/app/bin:/usr/bin:/mine"*":$COMMAND_DIR") pass "the user's own PATH is kept" ;;
        *) fail "the user's own PATH is kept" "$(path_of "$app")" ;;
    esac
    check "vkpost works with it" "$(inside "$app" 'vkpost --version')" "vkpost $version"
    installer --uninstall "$app"
    if grep -q '^MINE=1$' "$OVERRIDES/$app" && grep -q '^PATH=/app/bin:/usr/bin:/mine' "$OVERRIDES/$app" && grep -q '^filesystems=/mnt;$' "$OVERRIDES/$app" &&
        ! grep -qi vkpost "$OVERRIDES/$app"; then
        pass "--uninstall keeps the user's settings and removes vkPost's"
    else
        fail "--uninstall keeps the user's settings and removes vkPost's" "$(cat "$OVERRIDES/$app")"
    fi
    flatpak info --user org.freedesktop.Platform.VulkanLayer.vkPost >/dev/null 2>&1 && fail "--uninstall removes the extension" "it's still there"

    # an app without settings has none afterwards, one with a config of its own keeps it
    flatpak override --user --reset "$app"
    installer "$app"
    installer --uninstall "$app"
    [ ! -e "$OVERRIDES/$app" ] && pass "nothing is left of it" || fail "nothing is left of it" "$(cat "$OVERRIDES/$app")"
    rm -rf "${own:?}"
    mkdir -p "$own"
    echo 'effects = cas' >"$own/vkPost.conf"
    installer "$app"
    check "an app's own config is kept" "$(inside "$app" 'cat "$XDG_CONFIG_HOME/vkPost/vkPost.conf"')" "effects = cas"
    rm -rf "${own:?}"
done
rm -r "$CONFIG"

echo
echo "$PASSED passed, $FAILED failed"
[ "$FAILED" = 0 ]
