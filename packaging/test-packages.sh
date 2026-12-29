#!/usr/bin/env bash
# Installs the vkpost packages from a folder in a clean container of a distribution and checks that the Vulkan loader
# loads the layer, 64 and 32-bit, with /etc/vkPost.conf as config, and that the vkpost launcher enables it and loads the OpenGL library. Runs as root, e.g.:
#   docker run --rm -v "$PWD:/src:ro" -w /src fedora:latest packaging/test-packages.sh /src/packages
# Fedora and openSUSE use the .rpm packages, Debian and Ubuntu the .deb packages (both architectures together,
# in an i386 container only the i386 one), Arch the vkpost and lib32-vkpost packages (with [multilib] enabled).
# Mesa's lavapipe is the Vulkan driver (32-bit RADV on openSUSE).
set -uo pipefail

PACKAGES="$(realpath "${1:?usage: $0 <folder with the packages>}")"
SRC="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
. /etc/os-release
echo "== $PRETTY_NAME"

ARCHES=""   # the architectures to test: 64 and/or 32
set -e
case " $ID ${ID_LIKE:-} " in
    *" debian "* | *" ubuntu "*)
        export DEBIAN_FRONTEND=noninteractive
        native="$(dpkg --print-architecture)"
        if [ "$native" = amd64 ]; then
            dpkg --add-architecture i386
            apt-get update
            apt-get install -y --no-install-recommends "$PACKAGES"/vkPost-*-Debian-Ubuntu-64bit.deb "$PACKAGES"/vkPost-*-Debian-Ubuntu-32bit.deb \
                mesa-vulkan-drivers mesa-vulkan-drivers:i386 libvulkan1 libvulkan1:i386 gcc gcc-multilib libc6-dev
            ARCHES="64 32"
        else
            apt-get update
            apt-get install -y --no-install-recommends "$PACKAGES"/vkPost-*-Debian-Ubuntu-32bit.deb mesa-vulkan-drivers libvulkan1 gcc libc6-dev
            ARCHES="32"
        fi
        dpkg -l vkpost | tail -n +6
        CONFFILES="$(dpkg-query -W -f='${Conffiles}\n' vkpost | head -n1)"
        ;;
    *" fedora "*)
        # with the architecture on every library: given "name" and "name.i686", dnf can install only the i686 one
        dnf -y install "$PACKAGES"/vkPost-*-Fedora-openSUSE-64bit.rpm "$PACKAGES"/vkPost-*-Fedora-openSUSE-32bit.rpm gcc \
            mesa-vulkan-drivers.x86_64 mesa-vulkan-drivers.i686 vulkan-loader.x86_64 vulkan-loader.i686 \
            glibc-devel.x86_64 glibc-devel.i686 libatomic.x86_64 libatomic.i686 libgcc.x86_64 libgcc.i686
        rpm -q vkpost vkpost-32bit
        CONFFILES="$(rpm -qc vkpost vkpost-32bit | sort -u)"
        ARCHES="64 32"
        ;;
    *" suse "* | *" opensuse "*)
        # there is no 32-bit lavapipe; creating an instance only needs a driver that loads, RADV does without a GPU
        zypper --non-interactive install --allow-unsigned-rpm "$PACKAGES"/vkPost-*-Fedora-openSUSE-64bit.rpm "$PACKAGES"/vkPost-*-Fedora-openSUSE-32bit.rpm \
            libvulkan1 libvulkan1-32bit libvulkan_lvp libvulkan_radeon-32bit gcc gcc-32bit glibc-devel glibc-devel-32bit
        rpm -q vkpost vkpost-32bit
        CONFFILES="$(rpm -qc vkpost vkpost-32bit | sort -u)"
        ARCHES="64 32"
        ;;
    *" arch "*)
        grep -q '^\[multilib\]' /etc/pacman.conf || printf '\n[multilib]\nInclude = /etc/pacman.d/mirrorlist\n' >> /etc/pacman.conf
        pacman -Sy --noconfirm
        pacman -U --noconfirm "$PACKAGES"/vkPost-*-Arch-64bit.pkg.tar.zst "$PACKAGES"/vkPost-*-Arch-32bit.pkg.tar.zst
        pacman -S --noconfirm --needed vulkan-swrast lib32-vulkan-swrast vulkan-icd-loader lib32-vulkan-icd-loader \
            gcc lib32-glibc lib32-gcc-libs
        pacman -Q vkpost lib32-vkpost
        # "Backup Files    : etc/vkPost.conf    UNMODIFIED"
        CONFFILES="$(pacman -Qii vkpost | sed -n 's|^Backup Files *: *\([^ ]*\).*|/\1|p')"
        ARCHES="64 32"
        ;;
    *)
        echo "unknown distribution: $ID" >&2
        exit 1
        ;;
esac
set +e

PASSED=0
FAILED=0
check() {
    if [ "$2" = 0 ]; then echo "PASS  $1"; PASSED=$((PASSED + 1)); else echo "FAIL  $1"; FAILED=$((FAILED + 1)); return 1; fi
}

echo "$CONFFILES" | grep -q '/etc/vkPost.conf'
check "/etc/vkPost.conf is a config file of the package (kept on updates)" $?

# the settings app, in the 64-bit package: starts with the system's Python (the window is tested by
# tests/settings-app-in-container.sh)
case " $ARCHES " in *" 64 "*)
    [ -f /usr/share/applications/io.github.KowabungaOfficial.vkPost.desktop ] &&
        [ -f /usr/share/icons/hicolor/scalable/apps/io.github.KowabungaOfficial.vkPost.svg ] &&
        [ -f /usr/share/vkPost/settings/options.json ] && [ -x /usr/bin/vkpost-settings ]
    check "the settings app is installed" $?
    if command -v python3 >/dev/null; then
        vkpost gui --version | grep -q '^vkPost settings [0-9]'
        check "the settings app starts" $?
    fi
    ;;
esac

for bits in $ARCHES; do
    flag=""
    if [ "$bits" = 32 ] && [ "$(getconf LONG_BIT)" = 64 ]; then flag=-m32; fi
    cc $flag -o "/tmp/vulkan-instance-test-$bits" "$SRC/tests/vulkan-instance-test.c" -ldl ||
        { check "$bits-bit test program builds" 1; continue; }
    home="$(mktemp -d)"
    env -i PATH="$PATH" HOME="$home" ENABLE_VKPOST=1 VKPOST_LOG_LEVEL=info \
        "/tmp/vulkan-instance-test-$bits" >"/tmp/enabled-$bits.log" 2>&1
    code=$?
    cat "/tmp/enabled-$bits.log"
    [ $code = 0 ] && grep -q "vkCreateInstance: 0 ($bits-bit)" "/tmp/enabled-$bits.log" &&
        grep -q 'config file: /etc/vkPost.conf' "/tmp/enabled-$bits.log"
    if ! check "$bits-bit: the layer loads with ENABLE_VKPOST=1 and uses /etc/vkPost.conf" $?; then
        echo "--- the Vulkan loader's messages, and the libraries vkPost needs"
        env -i PATH="$PATH" HOME="$home" ENABLE_VKPOST=1 VK_LOADER_DEBUG=error,warn,layer \
            "/tmp/vulkan-instance-test-$bits" 2>&1 | grep -iE 'vkpost|error|warn' | head -n 30
        for lib in /usr/lib*/libvkpost.so /usr/lib/*-linux-gnu/libvkpost.so; do
            [ -f "$lib" ] && { echo "$lib:"; ldd "$lib" | grep -E 'not found|=>' ; }
        done
    fi
    env -i PATH="$PATH" HOME="$home" VKPOST_LOG_LEVEL=info "/tmp/vulkan-instance-test-$bits" >"/tmp/disabled-$bits.log" 2>&1
    ! grep -q vkPost "/tmp/disabled-$bits.log"
    check "$bits-bit: the layer stays off without ENABLE_VKPOST" $?
    # the vkpost launcher enables the layer and preloads the OpenGL library of the program's architecture ($LIB in its path)
    env -i PATH="$PATH" HOME="$home" VKPOST_LOG_LEVEL=info vkpost "/tmp/vulkan-instance-test-$bits" >"/tmp/launcher-$bits.log" 2>&1
    grep -q "vkCreateInstance: 0 ($bits-bit)" "/tmp/launcher-$bits.log" && grep -q 'config file: /etc/vkPost.conf' "/tmp/launcher-$bits.log" &&
        grep -q '^vkPost info:  application: vulkan-instance-test' "/tmp/launcher-$bits.log" # the layer's, not the OpenGL library's
    check "$bits-bit: the vkpost launcher enables the layer" $? || cat "/tmp/launcher-$bits.log"
    env -i PATH="$PATH" HOME="$home" LD_DEBUG=libs vkpost "/tmp/vulkan-instance-test-$bits" >"/tmp/opengl-$bits.log" 2>&1
    grep -q 'calling init: .*/libvkpost-gl.so' "/tmp/opengl-$bits.log" && ! grep -q 'cannot be preloaded' "/tmp/opengl-$bits.log"
    if ! check "$bits-bit: the vkpost launcher loads libvkpost-gl.so" $?; then
        grep -E 'libvkpost-gl|preload' "/tmp/opengl-$bits.log" | head -n 10
    fi
    rm -rf "$home"
done

echo "$PASSED passed, $FAILED failed"
[ "$FAILED" = 0 ]
