#!/usr/bin/env bash
# Web browsers with vkPost: Firefox with the OpenGL library (WebRender), Chrome or Chromium with the OpenGL library and
# with the Vulkan layer (--use-vulkan). Each shows a red page with a small spinning square on it, with
# `effects = color` and `colorSaturation = 0.5`. The test checks what the screen shows (half the saturation, once: a
# browser that draws only what changed must not get the effects again on what it kept) and that the effects can be
# turned off from outside with `vkpost toggle`.
#
# usage: tests/run-browser-tests.sh [build-dir]
#   FIREFOX=/path/to/firefox, CHROME=/path/to/chrome: the browsers (default: the ones in PATH); a missing one is skipped
#
# needs: Xvfb (if DISPLAY is not set) and ImageMagick. The Vulkan validation layer isn't used: it would report the
# browsers' own use of Vulkan.

set -u
# a crash in vkPost ends the program here, instead of being caught (tests/run-crash-tests.sh tests that)
export VKPOST_CRASH_GUARD=0

SRC_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="$(cd "${1:-$SRC_DIR/build}" && pwd)"
GL_LIB="$BUILD_DIR/src/libvkpost-gl.so"
LIB="$BUILD_DIR/src/libvkpost.so"
LAUNCHER="$BUILD_DIR/src/vkpost"

for file in "$GL_LIB" "$LIB" "$LAUNCHER"; do
    [ -f "$file" ] || { echo "$file not found, build first" >&2; exit 2; }
done

WORK="$(mktemp -d /tmp/vkpost-browser-tests-XXXXXX)"
XVFB_PID=""
BROWSER_PID=""
cleanup() {
    [ -n "$BROWSER_PID" ] && kill "$BROWSER_PID" 2>/dev/null
    [ -n "$XVFB_PID" ] && kill "$XVFB_PID" 2>/dev/null
    if [ "${FAILED:-0}" = 0 ]; then rm -rf "$WORK"; else echo "logs and screenshots are in $WORK (kept)"; fi
}
trap cleanup EXIT

if [ -z "${DISPLAY:-}" ]; then
    for n in $(seq 70 79); do
        if [ ! -e "/tmp/.X11-unix/X$n" ]; then
            Xvfb ":$n" -noreset -screen 0 1024x768x24 >/dev/null 2>&1 &
            XVFB_PID=$!
            export DISPLAY=":$n"
            sleep 2
            break
        fi
    done
fi

# the layer for this run only, a config without effects of its own, the control folders in WORK
export XDG_DATA_HOME="$WORK/data" XDG_CACHE_HOME="$WORK/cache" XDG_CONFIG_HOME="$WORK/config"
mkdir -p "$XDG_DATA_HOME/vulkan/implicit_layer.d" "$XDG_CONFIG_HOME"
sed "s|\"library_path\": \"[^\"]*\"|\"library_path\": \"$LIB\"|" "$BUILD_DIR/config/vkPost.json" \
    >"$XDG_DATA_HOME/vulkan/implicit_layer.d/vkPost.json"
export VKPOST_CONFIG_FILE="$WORK/vkPost.conf"
: >"$VKPOST_CONFIG_FILE"
export VKPOST_LOG_LEVEL=info
CONFIG="effects=color;colorSaturation=0.5"

PAGE="$WORK/page.html"
cat >"$PAGE" <<'HTML'
<!DOCTYPE html>
<html><head><style>
html, body { margin: 0; height: 100%; }
/* a box, not the page's background: Firefox draws the background again every frame, a box only where it changed */
#page { position: fixed; left: 0; top: 0; right: 0; bottom: 0; background: rgb(204, 51, 51); }
#spinner { position: fixed; left: 8px; top: 8px; width: 24px; height: 24px; background: #fff; animation: spin 1s linear infinite; }
@keyframes spin { from { transform: rotate(0deg); } to { transform: rotate(360deg); } }
</style></head><body><div id="page"></div><div id="spinner"></div></body></html>
HTML

PASSED=0
FAILED=0
FAILED_NAMES=()

# the color at the bottom of the browser window (640x480 at the top left corner), below any toolbar or bar
screen_color() {
    import -window root "$WORK/screen.png" 2>/dev/null &&
        convert "$WORK/screen.png" -format '%[fx:int(255*p{320,440}.r+0.5)],%[fx:int(255*p{320,440}.g+0.5)],%[fx:int(255*p{320,440}.b+0.5)]' info:
}

# within 4 of each component: "r,g,b" "r,g,b"
near() {
    awk -v a="$1" -v b="$2" 'BEGIN { if (split(a, x, ",") != 3) exit 1; split(b, y, ","); for (i = 1; i <= 3; i++) { d = x[i] - y[i]; if (d < -4 || d > 4) exit 1 } }'
}

# waits up to 60 seconds for the color, "" if it doesn't come
wait_color() {
    local color=""
    for _ in $(seq 30); do
        color="$(screen_color)"
        near "$color" "$1" && { echo "$color"; return 0; }
        sleep 2
    done
    echo "$color"
    return 1
}

# browser_test <name> <program> [arguments...]: the browser runs with VKPOST_CONFIG and whatever the caller exported
browser_test() {
    local name="$1"
    shift
    local log="$WORK/$name.log" problems="" color
    VKPOST_CONFIG="$CONFIG" timeout 180 "$@" >"$log" 2>&1 &
    BROWSER_PID=$!
    # half the saturation of rgb(204, 51, 51)
    color="$(wait_color "144,67,67")" || problems+="the page is $color, not 144,67,67 (effects not applied?); "
    if [ -z "$problems" ]; then
        # the spinner goes on: the rest of the page stays as it is
        sleep 6
        color="$(screen_color)"
        near "$color" "144,67,67" || problems+="after a while the page is $color: the effects were applied again on what the browser kept; "
        sh "$LAUNCHER" status >"$WORK/$name-status.txt" 2>&1
        grep -q "effects on" "$WORK/$name-status.txt" || problems+="vkpost status: $(tr '\n' ' ' <"$WORK/$name-status.txt"); "
        sh "$LAUNCHER" toggle >>"$WORK/$name-status.txt" 2>&1
        color="$(wait_color "204,51,51")" || problems+="after vkpost toggle the page is $color; "
    fi
    kill "$BROWSER_PID" 2>/dev/null
    wait "$BROWSER_PID" 2>/dev/null
    BROWSER_PID=""
    sleep 1
    grep -q 'vkPost err' "$log" && problems+="$(grep -m1 'vkPost err' "$log"); "
    if [ -z "$problems" ]; then
        echo "PASS  $name"
        PASSED=$((PASSED + 1))
    else
        echo "FAIL  $name: $problems"
        cp "$WORK/screen.png" "$WORK/$name.png" 2>/dev/null
        FAILED=$((FAILED + 1))
        FAILED_NAMES+=("$name")
    fi
}

# a snap can't load vkPost: it runs on the files of its own base snap, the system's libraries aren't there
is_snap() {
    case "$(readlink -f "$1")" in /snap/* | */snap/bin/*) return 0 ;; esac
    head -c 300 "$1" 2>/dev/null | grep -q '/snap/' # the wrapper script of the transitional package
}

FIREFOX="${FIREFOX:-$(command -v firefox || true)}"
if [ -n "$FIREFOX" ] && is_snap "$FIREFOX"; then
    echo "SKIP  Firefox ($FIREFOX is a snap)"
elif [ -n "$FIREFOX" ] && [ -x "$FIREFOX" ]; then
    echo "== Firefox: $("$FIREFOX" --version 2>/dev/null)"
    profile="$WORK/firefox-profile"
    mkdir -p "$profile"
    # no first-run pages; WebRender drawn with OpenGL also where Firefox would draw in software (Mesa's llvmpipe)
    cat >"$profile/user.js" <<'PREFS'
user_pref("browser.shell.checkDefaultBrowser", false);
user_pref("browser.startup.homepage_override.mstone", "ignore");
user_pref("browser.aboutwelcome.enabled", false);
user_pref("browser.preonboarding.enabled", false);
user_pref("termsofuse.bypassNotification", true);
user_pref("datareporting.policy.dataSubmissionPolicyBypassNotification", true);
user_pref("datareporting.policy.dataSubmissionEnabled", false);
user_pref("toolkit.telemetry.reportingpolicy.firstRun", false);
user_pref("app.update.auto", false);
user_pref("app.normandy.enabled", false);
user_pref("browser.startup.page", 0);
user_pref("gfx.webrender.all", true);
PREFS
    LD_PRELOAD="$GL_LIB" browser_test firefox-opengl "$FIREFOX" --no-remote --profile "$profile" --width 640 --height 480 "file://$PAGE"
else
    echo "SKIP  Firefox (not found; FIREFOX=/path/to/firefox)"
fi

CHROME="${CHROME:-$(command -v google-chrome || command -v google-chrome-stable || command -v chromium || command -v chromium-browser || true)}"
if [ -n "$CHROME" ] && is_snap "$CHROME"; then
    echo "SKIP  Chrome ($CHROME is a snap)"
elif [ -n "$CHROME" ] && [ -x "$CHROME" ]; then
    echo "== Chrome: $("$CHROME" --version 2>/dev/null)"
    chrome_args=(--no-first-run --no-default-browser-check --disable-sync --password-store=basic --disable-background-networking
                 --disable-component-update --window-position=0,0 --window-size=640,480 --ozone-platform=x11 --ignore-gpu-blocklist)
    # Chrome's sandbox needs user namespaces, which root and some systems (AppArmor's restrictions) don't have
    if [ "$(id -u)" = 0 ]; then
        chrome_args+=(--no-sandbox)
    elif timeout 60 "$CHROME" --headless=new --disable-gpu --user-data-dir="$WORK/chrome-probe" --dump-dom about:blank 2>&1 |
        grep -q 'No usable sandbox'; then
        echo "      (no usable sandbox for Chrome here, it runs with --no-sandbox)"
        chrome_args+=(--no-sandbox)
    fi
    LD_PRELOAD="$GL_LIB" browser_test chrome-opengl "$CHROME" --user-data-dir="$WORK/chrome-gl" "${chrome_args[@]}" "file://$PAGE"
    ENABLE_VKPOST=1 browser_test chrome-vulkan "$CHROME" --user-data-dir="$WORK/chrome-vulkan" "${chrome_args[@]}" --use-vulkan \
        --enable-features=Vulkan,VulkanFromANGLE,DefaultANGLEVulkan --use-angle=vulkan "file://$PAGE"
else
    echo "SKIP  Chrome (not found; CHROME=/path/to/chrome)"
fi

echo
echo "$PASSED passed, $FAILED failed"
[ "$FAILED" -eq 0 ] || { echo "failed: ${FAILED_NAMES[*]}"; exit 1; }
