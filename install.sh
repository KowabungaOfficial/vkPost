#!/usr/bin/env bash
# Installs vkPost for the current user, without root and without a package manager.
# Works on the Steam Deck (SteamOS) and on any other Linux distribution.
#
#   ./install.sh               install from the files next to this script (an extracted release),
#                              or download the latest release if there are none
#   ./install.sh --version v0.5.0   download and install a specific release
#   ./install.sh --uninstall   remove vkPost again (your config is kept)
#
# Afterwards start a game with ENABLE_VKPOST=1, e.g. in the Steam launch options: ENABLE_VKPOST=1 %command%
# and an OpenGL game with ~/.local/bin/vkpost-gl, e.g. ~/.local/bin/vkpost-gl %command%

set -euo pipefail

REPO="KowabungaOfficial/vkPost"
: "${HOME:?HOME is not set}"
DATA_HOME="${XDG_DATA_HOME:-$HOME/.local/share}"
CONFIG_HOME="${XDG_CONFIG_HOME:-$HOME/.config}"
LIB64_DIR="$HOME/.local/lib/vkpost"
LIB32_DIR="$HOME/.local/lib32/vkpost"
LAYER_DIR="$DATA_HOME/vulkan/implicit_layer.d"
# the OpenGL library for each architecture in a folder named like the dynamic loader's $LIB (lib64, lib32,
# lib/x86_64-linux-gnu, ...), so that one LD_PRELOAD path of the launcher fits 64 and 32-bit games
GL_DIR="$HOME/.local/lib/vkpost-gl"
BIN_DIR="$HOME/.local/bin"
CONFIG_DIR="$CONFIG_HOME/vkPost"

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]:-.}")" && pwd)" # "." when piped into bash
VERSION=""
ACTION="install"

while [ $# -gt 0 ]; do
    case "$1" in
        --uninstall) ACTION="uninstall" ;;
        --version)
            VERSION="${2:?--version needs a release tag like v0.5.0}"
            shift
            ;;
        -h | --help)
            sed -n '2,11p' "$0" | sed 's/^# \{0,1\}//'
            exit 0
            ;;
        *)
            echo "unknown option: $1" >&2
            exit 1
            ;;
    esac
    shift
done

uninstall() {
    rm -f "$LAYER_DIR/vkPost.x86_64.json" "$LAYER_DIR/vkPost.x86.json"
    rm -rf "$LIB64_DIR" "$LIB32_DIR" "$GL_DIR"
    if grep -q 'vkpost-gl' "$BIN_DIR/vkpost-gl" 2>/dev/null; then
        rm -f "$BIN_DIR/vkpost-gl"
    fi
    echo "vkPost was removed. Your config in $CONFIG_DIR was kept."
}

# writes a layer manifest; 32 and 64 bit need different layer names, the loader ignores the one with the wrong architecture.
# api_version is vulkan_api_version of meson.build (CI checks that they match)
write_manifest() {
    local file="$1" arch="$2" library="$3"
    cat >"$file" <<EOF
{
  "file_format_version" : "1.0.0",
  "layer" : {
    "name": "VK_LAYER_VKPOST_post_processing_$arch",
    "type": "GLOBAL",
    "library_path": "$library",
    "api_version": "1.4.372",
    "implementation_version": "1",
    "description": "A Post Processing Layer",
    "functions": {
      "vkGetInstanceProcAddr": "vkPost_GetInstanceProcAddr",
      "vkGetDeviceProcAddr":   "vkPost_GetDeviceProcAddr"
    },
    "enable_environment": {
      "ENABLE_VKPOST": "1"
    },
    "disable_environment": {
      "DISABLE_VKPOST": "1"
    }
  }
}
EOF
}

# what the dynamic loader makes of $LIB for 64-bit programs: it shows the path of a library it loaded with LD_DEBUG
lib_folder_64() {
    local probe candidate
    probe="$(mktemp -d)"
    for candidate in lib lib64 lib/x86_64-linux-gnu; do
        mkdir -p "$probe/$candidate"
        ln -s "$1" "$probe/$candidate/libvkpost-gl.so"
    done
    LD_DEBUG=libs LD_PRELOAD="$probe/\$LIB/libvkpost-gl.so" /bin/true 2>&1 |
        sed -n "s|.*calling init: $probe/\(.*\)/libvkpost-gl.so.*|\1|p" | head -n1
    rm -rf "$probe"
}

# the OpenGL version: the libraries and the vkpost-gl launcher
install_opengl() {
    [ -f "$SOURCE/lib/libvkpost-gl.so" ] && [ -f "$SOURCE/vkpost-gl" ] || return 0
    install -m 755 "$SOURCE/lib/libvkpost-gl.so" "$LIB64_DIR/libvkpost-gl.so"
    local lib64 name
    lib64="$(lib_folder_64 "$LIB64_DIR/libvkpost-gl.so")"
    if [ -z "$lib64" ]; then
        echo "warning: could not find the library folder names of this system, the OpenGL version is not installed" >&2
        rm -f "$LIB64_DIR/libvkpost-gl.so"
        return 0
    fi
    # every name $LIB can have, on this system and in the Steam Runtime's containers (Debian's names):
    # "lib" is 64-bit where $LIB is lib for 64-bit programs (Arch, SteamOS), else 32-bit (Fedora, openSUSE)
    local names64="lib64 lib/x86_64-linux-gnu" names32="lib32 lib/i386-linux-gnu"
    if [ "$lib64" = lib ]; then names64="$names64 lib"; else names32="$names32 lib"; fi
    rm -rf "$GL_DIR"
    for name in $names64; do
        mkdir -p "$GL_DIR/$name"
        ln -s "$LIB64_DIR/libvkpost-gl.so" "$GL_DIR/$name/libvkpost-gl.so"
    done
    if [ -f "$SOURCE/lib32/libvkpost-gl.so" ]; then
        mkdir -p "$LIB32_DIR"
        install -m 755 "$SOURCE/lib32/libvkpost-gl.so" "$LIB32_DIR/libvkpost-gl.so"
        for name in $names32; do
            mkdir -p "$GL_DIR/$name"
            ln -s "$LIB32_DIR/libvkpost-gl.so" "$GL_DIR/$name/libvkpost-gl.so"
        done
    fi
    mkdir -p "$BIN_DIR"
    sed "s|^default_library=.*|default_library='$GL_DIR/\$LIB/libvkpost-gl.so'|" "$SOURCE/vkpost-gl" >"$BIN_DIR/vkpost-gl"
    chmod 755 "$BIN_DIR/vkpost-gl"
}

if [ "$ACTION" = "uninstall" ]; then
    uninstall
    exit 0
fi

SOURCE="$SCRIPT_DIR"
if [ -n "$VERSION" ] || [ ! -f "$SOURCE/lib/libvkpost.so" ]; then
    command -v curl >/dev/null || { echo "curl is needed to download vkPost" >&2; exit 1; }
    TMP="$(mktemp -d)"
    trap 'rm -rf "$TMP"' EXIT
    if [ -z "$VERSION" ]; then
        VERSION="$(curl -fsSL "https://api.github.com/repos/$REPO/releases/latest" | sed -n 's/.*"tag_name": *"\([^"]*\)".*/\1/p' | head -n1)"
        [ -n "$VERSION" ] || { echo "could not find the latest vkPost release" >&2; exit 1; }
    fi
    ARCHIVE="vkPost-$VERSION-linux.tar.gz"
    echo "downloading vkPost $VERSION"
    curl -fL --progress-bar -o "$TMP/$ARCHIVE" "https://github.com/$REPO/releases/download/$VERSION/$ARCHIVE" || {
        echo "this release has no $ARCHIVE, releases since v0.5.0 have one" >&2
        exit 1
    }
    tar -xzf "$TMP/$ARCHIVE" -C "$TMP"
    SOURCE="$(dirname "$(find "$TMP" -path '*/lib/libvkpost.so' | head -n1)")/.."
    SOURCE="$(cd "$SOURCE" && pwd)"
fi

[ -f "$SOURCE/lib/libvkpost.so" ] || { echo "lib/libvkpost.so not found in $SOURCE" >&2; exit 1; }

# a vkPost layer from a package would apply the effects a second time
for dir in /usr/share/vulkan/implicit_layer.d /etc/vulkan/implicit_layer.d /usr/local/share/vulkan/implicit_layer.d; do
    if ls "$dir"/vkPost*.json >/dev/null 2>&1; then
        echo "warning: vkPost is also installed system wide in $dir, remove one of the installations" >&2
    fi
done

mkdir -p "$LIB64_DIR" "$LAYER_DIR" "$CONFIG_DIR"
install -m 755 "$SOURCE/lib/libvkpost.so" "$LIB64_DIR/libvkpost.so"
write_manifest "$LAYER_DIR/vkPost.x86_64.json" x86_64 "$LIB64_DIR/libvkpost.so"

if [ -f "$SOURCE/lib32/libvkpost.so" ]; then
    mkdir -p "$LIB32_DIR"
    install -m 755 "$SOURCE/lib32/libvkpost.so" "$LIB32_DIR/libvkpost.so"
    write_manifest "$LAYER_DIR/vkPost.x86.json" x86 "$LIB32_DIR/libvkpost.so"
fi

install_opengl
if [ -f "$CONFIG_DIR/vkPost.conf" ]; then
    echo "keeping your config $CONFIG_DIR/vkPost.conf"
    [ -f "$SOURCE/vkPost.conf" ] && install -m 644 "$SOURCE/vkPost.conf" "$CONFIG_DIR/vkPost.conf.example"
elif [ -f "$SOURCE/vkPost.conf" ]; then
    install -m 644 "$SOURCE/vkPost.conf" "$CONFIG_DIR/vkPost.conf"
fi

echo
echo "vkPost is installed."
echo "  config: $CONFIG_DIR/vkPost.conf (changes apply while the game is running)"
echo "  enable it per game with ENABLE_VKPOST=1, in Steam: right click the game > Properties > Launch Options:"
echo "      ENABLE_VKPOST=1 %command%"
if [ -f "$BIN_DIR/vkpost-gl" ]; then
    echo "  for OpenGL games use the launcher instead:"
    echo "      $BIN_DIR/vkpost-gl %command%"
fi
echo "  remove it again with: install.sh --uninstall"
