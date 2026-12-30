#!/usr/bin/env bash
# Tests install.sh from a folder like the release's portable tarball, made from a build: an install in a home folder
# with spaces, with the environment an AppImage can have (GOverlay runs install.sh), without /bin/true (NixOS), started
# with sh, odd characters in the home folder's name, a reinstall over an edited config, files for another architecture
# or a newer glibc, and the uninstall. The Vulkan loader has to load the installed layer, and with a display the
# launcher has to load the OpenGL library into an OpenGL program.
#
# usage: tests/test-install.sh <build dir> [<32-bit build dir>]
set -uo pipefail

BUILD_DIR="$(cd "${1:?usage: tests/test-install.sh <build dir> [<32-bit build dir>]}" && pwd)"
BUILD32_DIR="${2:-}"
SRC_DIR="$(cd "$(dirname "$0")/.." && pwd)"
WORK="$(mktemp -d)"
XVFB_PID=""
cleanup() {
    [ -n "$XVFB_PID" ] && kill "$XVFB_PID" 2>/dev/null
    rm -rf "$WORK"
}
trap cleanup EXIT
FAILED=0
# the default folders of each home folder
unset XDG_DATA_HOME XDG_CONFIG_HOME XDG_CACHE_HOME

pass() { echo "PASS $1"; }
fail() { echo "FAIL $1: $2"; FAILED=1; }

case "$(uname -m)" in
    aarch64 | arm64) ARCH=aarch64 ;;
    *) ARCH=x86_64 ;;
esac

# the portable folder, as the release workflow packs it
PORTABLE="$WORK/portable folder/vkPost-test"
mkdir -p "$PORTABLE/lib"
cp "$BUILD_DIR/src/libvkpost.so" "$BUILD_DIR/src/libvkpost-gl.so" "$PORTABLE/lib/"
if [ -n "$BUILD32_DIR" ]; then
    mkdir -p "$PORTABLE/lib32"
    cp "$BUILD32_DIR/src/libvkpost.so" "$BUILD32_DIR/src/libvkpost-gl.so" "$PORTABLE/lib32/"
fi
cp "$SRC_DIR/config/vkPost.conf" "$SRC_DIR/install.sh" "$BUILD_DIR/src/vkpost" "$PORTABLE/"
mkdir "$PORTABLE/app"
cp "$BUILD_DIR/app/app.py" "$SRC_DIR"/app/core.py "$SRC_DIR"/app/options.json "$SRC_DIR"/app/vkpost-settings.in "$SRC_DIR"/app/*.desktop "$PORTABLE/app/"
cp "$SRC_DIR/misc/vkPostLogo.svg" "$PORTABLE/app/io.github.KowabungaOfficial.vkPost.svg"

# checks an install in a home folder: the manifest, the libraries, the OpenGL folders and the launcher
check_install() {
    local name="$1" home="$2" with_gl="$3" problems="" manifest library launcher_library folder
    manifest="$home/.local/share/vulkan/implicit_layer.d/vkPost.$ARCH.json"
    if [ ! -f "$manifest" ]; then
        fail "$name" "no $manifest"
        return
    fi
    library="$(python3 -c 'import json, sys; print(json.load(open(sys.argv[1]))["layer"]["library_path"])' "$manifest" 2>&1)" ||
        problems+="the manifest isn't JSON: $library; "
    [ -f "$library" ] || problems+="the manifest's library $library isn't there; "
    grep -q "\"VK_LAYER_VKPOST_post_processing_$ARCH\"" "$manifest" || problems+="the layer name isn't for $ARCH; "
    [ -x "$home/.local/bin/vkpost" ] || problems+="no launcher; "
    [ -f "$home/.config/vkPost/vkPost.conf" ] || problems+="no config; "
    # shellcheck disable=SC2154 # default_library comes from the launcher
    launcher_library="$(eval "$(grep '^default_library=' "$home/.local/bin/vkpost")" && printf '%s' "$default_library")" ||
        problems+="the launcher's default_library isn't shell: $(grep '^default_library=' "$home/.local/bin/vkpost"); "
    if [ "$with_gl" = gl ]; then
        [ -n "$launcher_library" ] || problems+="the launcher has no OpenGL library; "
        # the folder the dynamic loader makes of $LIB has to have it, for 64-bit programs at least
        for folder in lib64 lib "lib/$ARCH-linux-gnu"; do
            [ -e "${launcher_library/\$LIB/$folder}" ] && break
            folder=""
        done
        [ -n "$folder" ] || problems+="no OpenGL library in $launcher_library for any of lib64, lib, lib/$ARCH-linux-gnu; "
        if [ -n "$BUILD32_DIR" ]; then
            [ -e "$home/.local/lib32/vkpost/libvkpost-gl.so" ] || problems+="no 32-bit OpenGL library; "
        fi
    fi
    # the settings app: started with nothing but its launcher, and in the desktop's menu
    settings="$(cd / && env HOME="$home" "$home/.local/bin/vkpost-settings" --version 2>&1)"
    case "$settings" in "vkPost settings "[0-9]*) ;; *) problems+="the settings app doesn't start: $settings; " ;; esac
    # (the desktop's way to read it: \\ is \, then the quotes of a shell, then %% is %)
    settings="$(python3 -c 'import re, shlex, sys
line = next(l for l in open(sys.argv[1]) if l.startswith("Exec="))[5:].strip()
print(shlex.split(re.sub(r"\\\\", lambda m: "\\", line))[0].replace("%%", "%"))' \
        "$home/.local/share/applications/io.github.KowabungaOfficial.vkPost.desktop" 2>&1)"
    [ "$settings" = "$home/.local/bin/vkpost-settings" ] || problems+="the menu entry starts $settings; "
    if command -v desktop-file-validate >/dev/null; then
        settings="$(desktop-file-validate "$home/.local/share/applications/io.github.KowabungaOfficial.vkPost.desktop" 2>&1)" || problems+="$settings; "
    fi
    if [ -z "$problems" ]; then pass "$name"; else fail "$name" "$problems"; fi
}

run_install() {
    local home="$1" log="$2"
    shift 2
    mkdir -p "$home"
    env HOME="$home" XDG_DATA_HOME= XDG_CONFIG_HOME= "$@" >"$log" 2>&1
}

echo "== a home folder with spaces"
HOME1="$WORK/home with spaces"
run_install "$HOME1" "$WORK/install1.log" bash "$PORTABLE/install.sh" || fail install "$(tail -3 "$WORK/install1.log")"
check_install install "$HOME1" gl

echo "== the Vulkan loader loads the installed layer"
if command -v vulkaninfo >/dev/null; then
    HOME="$HOME1" ENABLE_VKPOST=1 VK_LOADER_DEBUG=layer vulkaninfo --summary >"$WORK/vulkaninfo.log" 2>&1
    if grep -qi "Insert instance layer.*VK_LAYER_VKPOST_post_processing_$ARCH" "$WORK/vulkaninfo.log"; then
        pass loader
    else
        fail loader "$(grep -i vkpost "$WORK/vulkaninfo.log" | head -3)"
    fi
    HOME="$HOME1" VK_LOADER_DEBUG=layer "$HOME1/.local/bin/vkpost" vulkaninfo --summary >"$WORK/launcher.log" 2>&1
    if grep -qi "Insert instance layer.*VK_LAYER_VKPOST_post_processing_$ARCH" "$WORK/launcher.log"; then
        pass launcher-vulkan
    else
        fail launcher-vulkan "the launcher doesn't enable the layer"
    fi
else
    echo "(no vulkaninfo)"
fi

echo "== the launcher loads the OpenGL library"
if [ -z "${DISPLAY:-}" ] && command -v Xvfb >/dev/null; then
    for n in $(seq 80 89); do
        if [ ! -e "/tmp/.X11-unix/X$n" ]; then
            Xvfb ":$n" -noreset -screen 0 640x480x24 >/dev/null 2>&1 &
            XVFB_PID=$!
            export DISPLAY=":$n"
            sleep 2
            break
        fi
    done
fi
if [ -n "${DISPLAY:-}" ] && [ -x "$BUILD_DIR/tests/vkpost-gl-test-app" ]; then
    # the home folder has a space, which LD_PRELOAD can't have
    HOME="$HOME1" VKPOST_LOG_LEVEL=info VKPOST_CONFIG="effects=cas" "$HOME1/.local/bin/vkpost" \
        "$BUILD_DIR/tests/vkpost-gl-test-app" --frames 3 >"$WORK/launcher-gl.log" 2>&1
    if grep -q "vkPost info:  OpenGL application" "$WORK/launcher-gl.log" && ! grep -q "ERROR: ld.so" "$WORK/launcher-gl.log"; then
        pass launcher-opengl
    else
        fail launcher-opengl "$(grep -v '^$' "$WORK/launcher-gl.log" | head -3)"
    fi
else
    echo "(no display or no OpenGL test program)"
fi

echo "== from an AppImage: LD_DEBUG_OUTPUT, LD_PRELOAD and LD_LIBRARY_PATH of the caller"
HOME2="$WORK/home2"
mkdir -p "$WORK/applibs"
run_install "$HOME2" "$WORK/install2.log" env LD_DEBUG_OUTPUT="$WORK/debug" LD_PRELOAD=/nonexistent/libapp.so \
    LD_LIBRARY_PATH="$WORK/applibs" bash "$PORTABLE/install.sh" || fail appimage "$(tail -3 "$WORK/install2.log")"
check_install appimage "$HOME2" gl

echo "== without /bin/true and /usr/bin/true (NixOS)"
sed 's|for candidate in /bin/true /usr/bin/true /bin/sh|for candidate in /nonexistent/true /nonexistent/true2 /bin/sh|' \
    "$PORTABLE/install.sh" >"$PORTABLE/install-nixos.sh"
grep -q /nonexistent/true "$PORTABLE/install-nixos.sh" || fail nixos "the probe's program list changed, update this test"
run_install "$WORK/home3" "$WORK/install3.log" bash "$PORTABLE/install-nixos.sh" || fail nixos "$(tail -3 "$WORK/install3.log")"
check_install nixos "$WORK/home3" gl

echo "== started with sh"
run_install "$WORK/home4" "$WORK/install4.log" sh "$PORTABLE/install.sh" || fail sh "$(tail -3 "$WORK/install4.log")"
check_install sh "$WORK/home4" gl

echo "== a home folder with ' & | \" and \\ in its name"
HOME7="$WORK/odd 'home' & | \"x\" \\ end"
run_install "$HOME7" "$WORK/install7.log" bash "$PORTABLE/install.sh" || fail odd-home "$(tail -3 "$WORK/install7.log")"
check_install odd-home "$HOME7" gl
if command -v vulkaninfo >/dev/null; then
    HOME="$HOME7" VK_LOADER_DEBUG=layer "$HOME7/.local/bin/vkpost" vulkaninfo --summary >"$WORK/odd-home.log" 2>&1
    if grep -qi "Insert instance layer.*VK_LAYER_VKPOST_post_processing_$ARCH" "$WORK/odd-home.log"; then
        pass odd-home-loader
    else
        fail odd-home-loader "$(grep -i vkpost "$WORK/odd-home.log" | head -3)"
    fi
fi

echo "== a reinstall keeps the edited config"
echo "# my setting" >>"$HOME1/.config/vkPost/vkPost.conf"
run_install "$HOME1" "$WORK/install5.log" bash "$PORTABLE/install.sh" || fail reinstall "$(tail -3 "$WORK/install5.log")"
if [ "$(tail -n1 "$HOME1/.config/vkPost/vkPost.conf")" = "# my setting" ]; then
    pass reinstall-config
else
    fail reinstall-config "the config was replaced"
fi
check_install reinstall "$HOME1" gl

echo "== files for another architecture are refused"
OTHER="$WORK/other/vkPost-other"
mkdir -p "$OTHER/lib"
cp "$PORTABLE/install.sh" "$OTHER/"
cp "$PORTABLE/lib/libvkpost.so" "$OTHER/lib/"
if [ "$ARCH" = aarch64 ]; then machine='\x3e'; else machine='\xb7'; fi
printf '%b' "$machine" | dd of="$OTHER/lib/libvkpost.so" bs=1 seek=18 conv=notrunc 2>/dev/null
if run_install "$WORK/home6" "$WORK/install6.log" bash "$OTHER/install.sh"; then
    fail other-architecture "installed"
elif [ -e "$WORK/home6/.local/share/vulkan/implicit_layer.d/vkPost.$ARCH.json" ]; then
    fail other-architecture "the manifest was written"
else
    pass other-architecture
fi

echo "== files that need a newer glibc are refused"
OLD="$WORK/old/vkPost-new-glibc"
mkdir -p "$OLD/lib"
cp "$PORTABLE/install.sh" "$OLD/"
# the glibc versions it needs made ones that don't exist: GLIBC_2.3x becomes GLIBC_9.3x, the same length
python3 -c 'import sys; d = open(sys.argv[1], "rb").read(); open(sys.argv[2], "wb").write(d.replace(b"GLIBC_2.3", b"GLIBC_9.3"))' \
    "$PORTABLE/lib/libvkpost.so" "$OLD/lib/libvkpost.so"
if ! command -v ldd >/dev/null; then
    echo "(no ldd)"
elif run_install "$WORK/home8" "$WORK/install8.log" bash "$OLD/install.sh"; then
    fail new-glibc "installed: $(tail -2 "$WORK/install8.log")"
elif ! grep -q "glibc is too old.*GLIBC_9.3" "$WORK/install8.log"; then
    fail new-glibc "$(tail -2 "$WORK/install8.log")"
elif [ -e "$WORK/home8/.local/share/vulkan/implicit_layer.d/vkPost.$ARCH.json" ]; then
    fail new-glibc "the manifest was written"
else
    pass new-glibc
fi

echo "== the uninstall keeps only the config"
run_install "$HOME1" "$WORK/uninstall.log" bash "$PORTABLE/install.sh" --uninstall || fail uninstall "$(tail -3 "$WORK/uninstall.log")"
# vkPost's files (Mesa's shader cache, say, is there too)
left="$(cd "$HOME1" && find . \( -type f -o -type l \) -ipath '*vkpost*' ! -path './.config/vkPost/*' | sort)"
if [ -z "$left" ] && [ -f "$HOME1/.config/vkPost/vkPost.conf" ]; then
    pass uninstall
else
    fail uninstall "left: $left"
fi

if [ "$FAILED" -ne 0 ]; then
    echo "install tests failed"
    exit 1
fi
echo "install tests passed"
