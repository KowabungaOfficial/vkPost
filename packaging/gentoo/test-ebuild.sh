#!/usr/bin/env bash
# Builds and installs vkPost from this checkout with the ebuild, for 64 and 32-bit (abi_x86_32) and with Wayland, in a
# Gentoo system as root (CI: the gentoo/stage3 container), and checks what it installed.
#
# usage: packaging/gentoo/test-ebuild.sh
#   the Gentoo repository is used as it is, or downloaded when there is none; binary packages come from Gentoo's binhost
set -euo pipefail

SRC="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
VERSION="$(sed -n "s/^ *version: '\([^']*\)'.*/\1/p" "$SRC/meson.build" | head -n1)"
OVERLAY=/var/db/repos/vkpost-test

if [ ! -d /var/db/repos/gentoo/profiles ]; then
    mkdir -p /var/db/repos
    wget -q -O /tmp/gentoo-latest.tar.xz https://distfiles.gentoo.org/snapshots/gentoo-latest.tar.xz
    tar -xJf /tmp/gentoo-latest.tar.xz -C /var/db/repos
    mv /var/db/repos/gentoo-* /var/db/repos/gentoo
fi
# binary packages for what vkPost needs, without their signatures (no keys in a fresh container)
for conf in /etc/portage/binrepos.conf/*.conf; do
    [ -f "$conf" ] && sed -i 's/verify-signature = true/verify-signature = false/' "$conf"
done
cat >>/etc/portage/make.conf <<'CONF'
FEATURES="${FEATURES} getbinpkg -binpkg-request-signature -sandbox -usersandbox -ipc-sandbox -network-sandbox -pid-sandbox"
MAKEOPTS="-j$(nproc)"
CONF

# the overlay with this checkout's ebuild as the version of meson.build, and the checkout as its source
rm -rf "$OVERLAY"
mkdir -p "$OVERLAY" /etc/portage/repos.conf /etc/portage/package.use /etc/portage/package.accept_keywords
cp -R "$SRC/packaging/gentoo/." "$OVERLAY/"
echo vkpost-test >"$OVERLAY/profiles/repo_name"
cp "$OVERLAY/media-libs/vkpost/vkpost-9999.ebuild" "$OVERLAY/media-libs/vkpost/vkpost-$VERSION.ebuild"
rm -f "$OVERLAY/media-libs/vkpost/Manifest"
printf '[vkpost-test]\nlocation = %s\n' "$OVERLAY" >/etc/portage/repos.conf/vkpost-test.conf
DISTDIR="$(portageq envvar DISTDIR)"
mkdir -p "$DISTDIR"
tar -C "$SRC" --exclude=./.git --exclude='./build*' --exclude=./site --transform "s,^\.,vkPost-$VERSION," \
    -czf "$DISTDIR/vkpost-$VERSION.tar.gz" .
ebuild "$OVERLAY/media-libs/vkpost/vkpost-$VERSION.ebuild" manifest
echo "media-libs/vkpost ~amd64" >/etc/portage/package.accept_keywords/vkpost
echo "media-libs/vkpost abi_x86_32 wayland" >/etc/portage/package.use/vkpost

emerge --oneshot --getbinpkg --usepkg --autounmask-write --autounmask-continue --quiet-build=y \
    "=media-libs/vkpost-$VERSION::vkpost-test"

# what it installed: both libraries, the manifest, the launcher, the config and the presets
problems=""
for file in /usr/lib64/libvkpost.so /usr/lib/libvkpost.so /usr/lib64/libvkpost-gl.so /usr/lib/libvkpost-gl.so \
    /usr/share/vulkan/implicit_layer.d/vkPost.json /usr/bin/vkpost /etc/vkPost.conf; do
    [ -e "$file" ] || problems+=" missing $file;"
done
[ ! -d "$SRC/presets" ] || [ -f /usr/share/vkPost/presets/sharpen.conf ] || problems+=" no presets;"
grep -q "ELF 32-bit" <<<"$(file -L /usr/lib/libvkpost.so)" || problems+=" /usr/lib/libvkpost.so isn't 32-bit;"
# shellcheck disable=SC2016 # $LIB is for the dynamic loader, as it is in the launcher
grep -q 'default_library=./usr/$LIB/libvkpost-gl.so' /usr/bin/vkpost || problems+=" the launcher's library path;"
if [ -n "$problems" ]; then
    echo "FAIL:$problems"
    exit 1
fi
echo "the ebuild built and installed vkPost $VERSION for 64 and 32-bit"
