#!/usr/bin/env bash
# Installs vkPost for the current user, without root and without a package manager.
# Works on the Steam Deck (SteamOS) and on any other Linux distribution, on x86-64 (with 32-bit) and on ARM64 (aarch64).
#
#   ./install.sh               install from the files next to this script (an extracted release),
#                              or download the latest release if there are none
#   ./install.sh --version v0.5.0   download and install a specific release
#   ./install.sh --uninstall   remove vkPost again (your config is kept)
#
# Afterwards start a game with the launcher ~/.local/bin/vkpost, e.g. in the Steam launch options:
# ~/.local/bin/vkpost %command% (Vulkan, DirectX and OpenGL games), or with ENABLE_VKPOST=1 (Vulkan and DirectX games)

# it's a bash script: started with sh (dash on Debian and Ubuntu), it starts itself again with bash
if [ -z "${BASH_VERSION:-}" ]; then
    if [ -f "$0" ] && command -v bash >/dev/null 2>&1; then
        exec bash "$0" "$@"
    fi
    echo "the vkPost installer needs bash: bash install.sh (or curl ... | bash)" >&2
    exit 1
fi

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
# the presets that come with vkPost (vkpost presets import NAME), next to the user's own
PRESETS_DIR="$DATA_HOME/vkPost/presets"
# the settings app, vkpost-settings, with its entry in the desktop's menu
SETTINGS_DIR="$DATA_HOME/vkPost/settings"
APP_ID="io.github.KowabungaOfficial.vkPost"
DESKTOP_FILE="$DATA_HOME/applications/$APP_ID.desktop"
ICON_FILE="$DATA_HOME/icons/hicolor/scalable/apps/$APP_ID.svg"

# the architecture: x86-64 (with the 32-bit libraries) or ARM64
case "$(uname -m)" in
    x86_64 | amd64) ARCH="x86_64" TRIPLE="x86_64-linux-gnu" ELF_MACHINE="3e00" ;;
    aarch64 | arm64) ARCH="aarch64" TRIPLE="aarch64-linux-gnu" ELF_MACHINE="b700" ;;
    *) ARCH="" ;;
esac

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
    rm -f "$LAYER_DIR/vkPost.x86_64.json" "$LAYER_DIR/vkPost.x86.json" "$LAYER_DIR/vkPost.aarch64.json"
    rm -rf "$LIB64_DIR" "$LIB32_DIR" "$GL_DIR"
    if grep -q 'ENABLE_VKPOST' "$BIN_DIR/vkpost" 2>/dev/null; then
        rm -f "$BIN_DIR/vkpost"
    fi
    # the presets it installed (the list says which), not the user's own
    if [ -f "$PRESETS_DIR/.vkpost-installed" ]; then
        while IFS= read -r preset; do
            [ -n "$preset" ] && rm -f "$PRESETS_DIR/$preset"
        done <"$PRESETS_DIR/.vkpost-installed"
        rm -f "$PRESETS_DIR/.vkpost-installed"
        rmdir "$PRESETS_DIR" 2>/dev/null || true
    fi
    rm -rf "$SETTINGS_DIR"
    rm -f "$BIN_DIR/vkpost-settings" "$DESKTOP_FILE" "$ICON_FILE"
    # compiled shaders, made again when needed
    rm -rf "${XDG_CACHE_HOME:-$HOME/.cache}/vkPost"
    echo "vkPost was removed. Your config in $CONFIG_DIR was kept."
}

# writes a layer manifest; 32 and 64 bit need different layer names, the loader ignores the one with the wrong architecture.
# api_version is vulkan_api_version of meson.build (CI checks that they match)
write_manifest() {
    local file="$1" arch="$2" library="$3"
    # a JSON string: \ and " of the home folder's name escaped
    library="${library//\\/\\\\}"
    library="${library//\"/\\\"}"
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
    local probe candidate program=""
    probe="$(mktemp -d)"
    for candidate in lib lib64 "lib/$TRIPLE"; do
        mkdir -p "$probe/$candidate"
        ln -s "$1" "$probe/$candidate/libvkpost-gl.so"
    done
    # a program of the system, which its dynamic loader starts (NixOS has /bin/sh but no /bin/true)
    for candidate in /bin/true /usr/bin/true /bin/sh; do
        if [ -x "$candidate" ]; then
            program="$candidate"
            break
        fi
    done
    # in an empty environment: the caller's LD_DEBUG_OUTPUT, LD_PRELOAD or LD_LIBRARY_PATH (an AppImage's, say) would
    # get in the way
    if [ -n "$program" ]; then
        env -i LD_DEBUG=libs LD_PRELOAD="$probe/\$LIB/libvkpost-gl.so" "$program" -c : 2>&1 |
            sed -n "s|.*calling init: $probe/\(.*\)/libvkpost-gl.so.*|\1|p" | head -n1 || true
    fi
    rm -rf "$probe"
}

# the vkpost launcher (for every game: it enables the Vulkan layer and loads the OpenGL library), with the path of
# the OpenGL library, or none if the OpenGL version can't be installed
write_launcher() {
    local line quoted="'${1//\'/\'\\\'\'}'"
    mkdir -p "$BIN_DIR"
    # line by line rather than with sed, which would take |, & or \ of the home folder's name for its own
    while IFS= read -r line || [ -n "$line" ]; do
        case "$line" in
            default_library=*) printf 'default_library=%s\n' "$quoted" ;;
            *) printf '%s\n' "$line" ;;
        esac
    done <"$SOURCE/vkpost" >"$BIN_DIR/vkpost"
    chmod 755 "$BIN_DIR/vkpost"
}

# the OpenGL version: the libraries, and the launcher
install_opengl() {
    [ -f "$SOURCE/vkpost" ] || return 0
    [ -f "$SOURCE/lib/libvkpost-gl.so" ] || { write_launcher ""; return 0; }
    install -m 755 "$SOURCE/lib/libvkpost-gl.so" "$LIB64_DIR/libvkpost-gl.so"
    local lib64 name
    lib64="$(lib_folder_64 "$LIB64_DIR/libvkpost-gl.so")"
    if [ -z "$lib64" ]; then
        echo "warning: could not find the library folder names of this system, the OpenGL version is not installed" >&2
        rm -f "$LIB64_DIR/libvkpost-gl.so"
        write_launcher ""
        return 0
    fi
    # every name $LIB can have, on this system and in the Steam Runtime's containers (Debian's names):
    # "lib" is 64-bit where $LIB is lib for 64-bit programs (Arch, SteamOS), else 32-bit (Fedora, openSUSE)
    local names64="lib64 lib/$TRIPLE" names32="lib32 lib/i386-linux-gnu"
    if [ "$lib64" = lib ]; then names64="$names64 lib"; else names32="$names32 lib"; fi
    rm -rf "$GL_DIR"
    for name in $names64; do
        mkdir -p "$GL_DIR/$name"
        ln -s "$LIB64_DIR/libvkpost-gl.so" "$GL_DIR/$name/libvkpost-gl.so"
    done
    if [ "$ARCH" = x86_64 ] && [ -f "$SOURCE/lib32/libvkpost-gl.so" ]; then
        mkdir -p "$LIB32_DIR"
        install -m 755 "$SOURCE/lib32/libvkpost-gl.so" "$LIB32_DIR/libvkpost-gl.so"
        for name in $names32; do
            mkdir -p "$GL_DIR/$name"
            ln -s "$LIB32_DIR/libvkpost-gl.so" "$GL_DIR/$name/libvkpost-gl.so"
        done
    fi
    write_launcher "$GL_DIR/\$LIB/libvkpost-gl.so"
}

# the machine a library is for, from its ELF header (e_machine): 3e00 x86-64, b700 ARM64
elf_machine() {
    od -An -tx1 -j18 -N2 "$1" 2>/dev/null | tr -d ' \n'
}

if [ "$ACTION" = "uninstall" ]; then
    uninstall
    exit 0
fi

[ -n "$ARCH" ] || { echo "vkPost is built for x86-64 and ARM64 (aarch64), not for $(uname -m)" >&2; exit 1; }

SOURCE="$SCRIPT_DIR"
if [ -n "$VERSION" ] || [ ! -f "$SOURCE/lib/libvkpost.so" ]; then
    command -v curl >/dev/null || { echo "curl is needed to download vkPost" >&2; exit 1; }
    TMP="$(mktemp -d)"
    trap 'rm -rf "$TMP"' EXIT
    if [ -z "$VERSION" ]; then
        # the newest release that has the file for this computer: one that was just published has none yet, while its
        # files are being built
        RELEASES="$(curl -fsSL "https://api.github.com/repos/$REPO/releases")" || RELEASES=""
        case "$ARCH" in
            aarch64) FILE='Linux-ARM64' ;;
            *) FILE='SteamDeck-Linux' ;;
        esac
        VERSION="$(sed -n "s|.*/releases/download/\\([^/\"]*\\)/vkPost-[^/\"]*-$FILE\\.tar\\.gz\".*|\\1|p" <<<"$RELEASES" | sed -n 1p)"
        [ -n "$VERSION" ] || { echo "could not find the latest vkPost release" >&2; exit 1; }
    fi
    if [ "$ARCH" = aarch64 ]; then
        ARCHIVE="vkPost-${VERSION#v}-Linux-ARM64.tar.gz"
    else
        # vkPost-<version>-SteamDeck-Linux.tar.gz from 0.9.1 on, vkPost-v<version>-linux.tar.gz before. Asked for with
        # the first byte: GitHub's download links refuse a HEAD request (curl -I) also for files that are there
        ARCHIVE="vkPost-${VERSION#v}-SteamDeck-Linux.tar.gz"
        curl -fsL -r 0-0 -o /dev/null "https://github.com/$REPO/releases/download/$VERSION/$ARCHIVE" || ARCHIVE="vkPost-$VERSION-linux.tar.gz"
    fi
    echo "downloading vkPost $VERSION"
    curl -fL --progress-bar -o "$TMP/$ARCHIVE" "https://github.com/$REPO/releases/download/$VERSION/$ARCHIVE" || {
        if [ "$ARCH" = aarch64 ]; then
            echo "this release has no $ARCHIVE (ARM64 builds are there from 0.9.1 on)" >&2
        else
            echo "this release has no vkPost-${VERSION#v}-SteamDeck-Linux.tar.gz or vkPost-$VERSION-linux.tar.gz, releases since v0.5.0 have one" >&2
        fi
        exit 1
    }
    tar -xzf "$TMP/$ARCHIVE" -C "$TMP"
    SOURCE="$(dirname "$(find "$TMP" -path '*/lib/libvkpost.so' | head -n1)")/.."
    SOURCE="$(cd "$SOURCE" && pwd)"
fi

[ -f "$SOURCE/lib/libvkpost.so" ] || { echo "lib/libvkpost.so not found in $SOURCE" >&2; exit 1; }
if [ "$(elf_machine "$SOURCE/lib/libvkpost.so")" != "$ELF_MACHINE" ]; then
    if [ "$ARCH" = aarch64 ]; then
        echo "these files are for x86-64; on ARM64 use vkPost-<version>-Linux-ARM64.tar.gz" >&2
    else
        echo "these files are for another architecture; on x86-64 use vkPost-<version>-SteamDeck-Linux.tar.gz" >&2
    fi
    exit 1
fi

# the release files need glibc 2.35 or newer (Ubuntu 22.04, Debian 12, SteamOS 3): with an older one no game could
# load them. Only a glibc version the system's dynamic loader lacks stops the install; a missing library (libX11 outside
# Steam's runtime on NixOS) doesn't
if command -v ldd >/dev/null 2>&1; then
    too_old="$(env -i ldd "$SOURCE/lib/libvkpost.so" 2>&1 | grep -o "version .GLIBC_[0-9.]*. not found" | head -n1 || true)"
    if [ -n "$too_old" ]; then
        echo "this system's glibc is too old for vkPost's release files ($too_old): use your distribution's vkPost" >&2
        echo "package, or build vkPost from source (see the README)" >&2
        exit 1
    fi
fi

# a vkPost layer from a package would apply the effects a second time
for dir in /usr/share/vulkan/implicit_layer.d /etc/vulkan/implicit_layer.d /usr/local/share/vulkan/implicit_layer.d; do
    if ls "$dir"/vkPost*.json >/dev/null 2>&1; then
        echo "warning: vkPost is also installed system wide in $dir, remove one of the installations" >&2
    fi
done

mkdir -p "$LIB64_DIR" "$LAYER_DIR" "$CONFIG_DIR"
install -m 755 "$SOURCE/lib/libvkpost.so" "$LIB64_DIR/libvkpost.so"
write_manifest "$LAYER_DIR/vkPost.$ARCH.json" "$ARCH" "$LIB64_DIR/libvkpost.so"

if [ "$ARCH" = x86_64 ] && [ -f "$SOURCE/lib32/libvkpost.so" ]; then
    mkdir -p "$LIB32_DIR"
    install -m 755 "$SOURCE/lib32/libvkpost.so" "$LIB32_DIR/libvkpost.so"
    write_manifest "$LAYER_DIR/vkPost.x86.json" x86 "$LIB32_DIR/libvkpost.so"
fi

install_opengl
if [ -d "$SOURCE/presets" ]; then
    mkdir -p "$PRESETS_DIR"
    : >"$PRESETS_DIR/.vkpost-installed"
    for preset in "$SOURCE"/presets/*.conf; do
        [ -f "$preset" ] || continue
        install -m 644 "$preset" "$PRESETS_DIR/"
        basename "$preset" >>"$PRESETS_DIR/.vkpost-installed"
    done
fi
if [ -f "$SOURCE/app/app.py" ]; then
    mkdir -p "$SETTINGS_DIR" "$BIN_DIR" "$(dirname "$DESKTOP_FILE")" "$(dirname "$ICON_FILE")"
    install -m 644 "$SOURCE/app/app.py" "$SOURCE/app/core.py" "$SOURCE/app/options.json" "$SETTINGS_DIR/"
    # with the folder it is in, wherever XDG_DATA_HOME is
    launcher="$(cat "$SOURCE/app/vkpost-settings.in")"
    quoted_dir="$(printf '%s' "$SETTINGS_DIR" | sed 's/[\\"$`]/\\&/g')"
    printf '%s\n' "${launcher//@settings_dir@/"$quoted_dir"}" >"$BIN_DIR/vkpost-settings"
    chmod 755 "$BIN_DIR/vkpost-settings"
    install -m 644 "$SOURCE/app/$APP_ID.svg" "$ICON_FILE"
    # the desktop may not have ~/.local/bin in its PATH; quoted as the Desktop Entry Specification asks
    quoted_path="$(printf '%s' "$BIN_DIR/vkpost-settings" | sed 's/\\/\\\\\\\\/g; s/["$`]/\\\\&/g; s/%/%%/g')"
    while IFS= read -r line; do
        [ "${line%%=*}" = Exec ] && line="Exec=\"$quoted_path\""
        printf '%s\n' "$line"
    done <"$SOURCE/app/$APP_ID.desktop" >"$DESKTOP_FILE"
    command -v update-desktop-database >/dev/null 2>&1 && update-desktop-database -q "$(dirname "$DESKTOP_FILE")" 2>/dev/null || true
fi
if [ -f "$CONFIG_DIR/vkPost.conf" ]; then
    echo "keeping your config $CONFIG_DIR/vkPost.conf"
    [ -f "$SOURCE/vkPost.conf" ] && install -m 644 "$SOURCE/vkPost.conf" "$CONFIG_DIR/vkPost.conf.example"
elif [ -f "$SOURCE/vkPost.conf" ]; then
    install -m 644 "$SOURCE/vkPost.conf" "$CONFIG_DIR/vkPost.conf"
fi

echo
echo "vkPost is installed."
echo "  config: $CONFIG_DIR/vkPost.conf (changes apply while the game is running)"
if [ -f "$BIN_DIR/vkpost" ]; then
    echo "  start a game with the launcher, it works for Vulkan, DirectX and OpenGL games."
    echo "  In Steam: right click the game > Properties > Launch Options:"
    echo "      $BIN_DIR/vkpost %command%"
    echo "  (ENABLE_VKPOST=1 %command% works too, for Vulkan and DirectX games)"
else
    echo "  enable it per game with ENABLE_VKPOST=1, in Steam: right click the game > Properties > Launch Options:"
    echo "      ENABLE_VKPOST=1 %command%"
fi
if [ -f "$SETTINGS_DIR/app.py" ]; then
    echo "  the settings app: vkPost in your desktop's menu, or $BIN_DIR/vkpost-settings"
fi
echo "  remove it again with: install.sh --uninstall"
