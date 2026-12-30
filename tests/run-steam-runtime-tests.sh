#!/usr/bin/env bash
# Runs vkPost in Steam's container runtime, Steam Linux Runtime 3.0 'sniper' (native Steam games and Proton run in it),
# the way `vkpost %command%` does in Steam: the launcher wraps the runtime's entry point, which starts the program in a
# container (pressure-vessel) with the host's graphics drivers. The OpenGL library has to be preloaded into the program
# in the container and the Vulkan layer found there, from the files installed on the host.
#
# Needs vkPost installed on the host (meson install with the prefix /usr), a build folder configured with -Dtests=true
# below the home folder (the container sees the home folder), an X server or Xvfb, and the runtime unpacked:
#   tests/run-steam-runtime-tests.sh <path of SteamLinuxRuntime_sniper> <build folder>
set -uo pipefail
# a crash in vkPost ends the program here, instead of being caught (tests/run-crash-tests.sh tests that)
export VKPOST_CRASH_GUARD=0

RUNTIME="$(realpath "${1:?usage: $0 <SteamLinuxRuntime_sniper folder> <build folder>}")"
BUILD_DIR="$(realpath "${2:?usage: $0 <SteamLinuxRuntime_sniper folder> <build folder>}")"
SRC="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
ENTRY="$RUNTIME/_v2-entry-point"
APP="$BUILD_DIR/tests/vkpost-gl-test-app"
[ -x "$ENTRY" ] || { echo "no $ENTRY" >&2; exit 1; }
[ -x "$APP" ] || { echo "no $APP, configure the build with -Dtests=true" >&2; exit 1; }
command -v vkpost >/dev/null || { echo "vkpost isn't installed" >&2; exit 1; }

# the container shares the home folder and the current folder with the host, not /tmp's subfolders of other users
WORK="$(mktemp -d -p "$BUILD_DIR" steam-runtime-tests.XXXXXX)"
XVFB_PID=""
PASSED=0
FAILED=0
cleanup() {
    [ -n "$XVFB_PID" ] && kill "$XVFB_PID" 2>/dev/null
    if [ "$FAILED" = 0 ]; then rm -rf "$WORK"; else echo "logs are in $WORK (kept)"; fi
}
trap cleanup EXIT

pass() { echo "PASS  $1"; PASSED=$((PASSED + 1)); }
fail() {
    echo "FAIL  $1: $2"
    FAILED=$((FAILED + 1))
    echo "---- last lines of $1.log"
    tail -n 40 "$WORK/$1.log" | sed 's/^/    /'
}

if [ -z "${DISPLAY:-}" ]; then
    for display in $(seq 90 120); do
        [ -e "/tmp/.X11-unix/X$display" ] && continue
        Xvfb ":$display" -noreset -screen 0 1280x1024x24 >/dev/null 2>&1 &
        XVFB_PID=$!
        export DISPLAY=":$display"
        break
    done
    for _ in $(seq 1 50); do xdpyinfo >/dev/null 2>&1 && break; sleep 0.1; done
fi

cc -o "$WORK/vulkan-instance-test" "$SRC/tests/vulkan-instance-test.c" -ldl || { echo "can't build the Vulkan test program"; exit 1; }

GRAY="effects=color;colorSaturation=0"
# the program's frame, read back by the program: the top half red (204,51,51), the bottom half blue, in gray
GRAY_TOP="84,84,84"
GRAY_BOTTOM="62,62,62"

# run <name> <command...>: runs the command (with the runtime's entry point in it) with a time limit, output in <name>.log
run() {
    local name="$1"
    shift
    (cd "$WORK" && timeout 300 "$@") >"$WORK/$name.log" 2>&1
}

echo "== $(grep -v -m1 '^#' "$RUNTIME/VERSIONS.txt" 2>/dev/null || basename "$RUNTIME")"

# an OpenGL program started with the launcher: the OpenGL library is preloaded into it inside the container
name=launcher-opengl
VKPOST_CONFIG="$GRAY" VKPOST_LOG_LEVEL=info run "$name" vkpost "$ENTRY" --verb=waitforexitandrun -- "$APP" --frames 6
code=$?
problems=""
[ "$code" = 0 ] || problems+="exit code $code; "
grep -q 'vkPost info:  OpenGL application: vkpost-gl-test-app' "$WORK/$name.log" || problems+="the OpenGL library wasn't loaded in the container; "
grep -q "^pixel top $GRAY_TOP" "$WORK/$name.log" || problems+="$(grep -m1 '^pixel top' "$WORK/$name.log" || echo 'no pixels'), not the effect's; "
grep -q "^pixel bottom $GRAY_BOTTOM" "$WORK/$name.log" || problems+="$(grep -m1 '^pixel bottom' "$WORK/$name.log" || echo 'no pixels'); "
grep -q '^state ok' "$WORK/$name.log" || problems+="the program's OpenGL state changed; "
grep -q 'vkPost err' "$WORK/$name.log" && problems+="$(grep -m1 'vkPost err' "$WORK/$name.log"); "
if [ -z "$problems" ]; then pass "$name"; else fail "$name" "$problems"; fi

# a Vulkan program started with the launcher: the layer is found and loaded inside the container
name=launcher-vulkan
VKPOST_LOG_LEVEL=info run "$name" vkpost "$ENTRY" --verb=waitforexitandrun -- "$WORK/vulkan-instance-test"
code=$?
problems=""
[ "$code" = 0 ] || problems+="exit code $code; "
grep -q 'vkCreateInstance: 0 (64-bit)' "$WORK/$name.log" || problems+="no Vulkan instance; "
grep -q '^vkPost info:  application: vulkan-instance-test' "$WORK/$name.log" || problems+="the Vulkan layer wasn't loaded in the container; "
if [ -z "$problems" ]; then pass "$name"; else fail "$name" "$problems"; fi

# ENABLE_VKPOST=1 without the launcher, like in Steam's launch options: the layer, and no OpenGL library
name=enable-vulkan
ENABLE_VKPOST=1 VKPOST_LOG_LEVEL=info run "$name" "$ENTRY" --verb=waitforexitandrun -- "$WORK/vulkan-instance-test"
code=$?
problems=""
[ "$code" = 0 ] || problems+="exit code $code; "
grep -q '^vkPost info:  application: vulkan-instance-test' "$WORK/$name.log" || problems+="the Vulkan layer wasn't loaded in the container; "
if [ -z "$problems" ]; then pass "$name"; else fail "$name" "$problems"; fi

# control from the host: the program runs in the container, `vkpost status` and `vkpost off` on the host see it through
# its folder in ~/.cache/vkPost/control (the container shares the home folder) and turn its effects off
name=control-from-host
(cd "$WORK" && VKPOST_CONFIG="$GRAY" VKPOST_LOG_LEVEL=info timeout 300 vkpost "$ENTRY" --verb=waitforexitandrun -- \
    "$APP" --frames 400 --wait-ms 50 >"$WORK/$name.log" 2>&1) &
control_pid=$!
problems=""
seen=""
for _ in $(seq 1 600); do
    seen="$(vkpost status 2>/dev/null | grep '^vkpost-gl-test-app (OpenGL' || true)"
    [ -n "$seen" ] && break
    sleep 0.1
done
if [ -z "$seen" ]; then
    problems+="vkpost status doesn't see the program in the container: $(vkpost status 2>&1); "
else
    vkpost off --app vkpost-gl-test-app >>"$WORK/$name-cli.log" 2>&1 || problems+="vkpost off failed: $(cat "$WORK/$name-cli.log"); "
    vkpost status | grep -q "^vkpost-gl-test-app (OpenGL.*effects off" || problems+="status after off: $(vkpost status 2>&1); "
fi
wait "$control_pid"
grep -q "^pixel top 204,51,51" "$WORK/$name.log" || problems+="$(grep -m1 '^pixel top' "$WORK/$name.log" || echo 'no pixels'), the effects weren't off at the end; "
grep -q 'vkPost err' "$WORK/$name.log" && problems+="$(grep -m1 'vkPost err' "$WORK/$name.log"); "
if [ -z "$problems" ]; then pass "$name"; else fail "$name" "$problems"; fi

# nothing asked for: no vkPost in the container
name=off
VKPOST_LOG_LEVEL=info run "$name" "$ENTRY" --verb=waitforexitandrun -- "$APP" --frames 3
code=$?
problems=""
[ "$code" = 0 ] || problems+="exit code $code; "
grep -q 'vkPost' "$WORK/$name.log" && problems+="vkPost was loaded without being asked for; "
grep -q '^pixel top 204,51,51' "$WORK/$name.log" || problems+="$(grep -m1 '^pixel top' "$WORK/$name.log" || echo 'no pixels'); "
if [ -z "$problems" ]; then pass "$name"; else fail "$name" "$problems"; fi

echo "$PASSED passed, $FAILED failed"
[ "$FAILED" = 0 ]
