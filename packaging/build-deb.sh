#!/usr/bin/env bash
# Builds the vkpost .deb for the architecture of the system it runs on, as root in a Debian container, e.g.:
#   docker run --rm -v "$PWD:/src:ro" -v "$PWD/packages:/out" -w /src debian:bookworm packaging/build-deb.sh /out
#   docker run --rm -v "$PWD:/src:ro" -v "$PWD/packages:/out" -w /src i386/debian:bookworm packaging/build-deb.sh /out
# Built on Debian 12 (bookworm), the packages also install on newer Debian and on Ubuntu.
set -euo pipefail

OUT="$(realpath -m "${1:-packages}")"
SRC="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
VERSION="$(sed -n "s/^ *version: '\([^']*\)'.*/\1/p" "$SRC/meson.build" | head -n1)"

export DEBIAN_FRONTEND=noninteractive
apt-get update
apt-get install -y --no-install-recommends build-essential dpkg-dev debhelper meson ninja-build pkgconf \
    glslang-tools libvulkan-dev libx11-dev libwayland-dev libxkbcommon-dev

# build a copy, the checkout may be read-only or belong to someone else
WORK="$(mktemp -d)"
mkdir "$WORK/vkpost-$VERSION"
tar -C "$SRC" --exclude=./.git --exclude='./build*' --exclude=./packages --exclude=./debian -cf - . |
    tar -C "$WORK/vkpost-$VERSION" -xf -
cd "$WORK/vkpost-$VERSION"
cp -r packaging/debian debian
sed -i "1s/(.*)/($VERSION-1)/" debian/changelog

dpkg-buildpackage -b -us -uc

mkdir -p "$OUT"
cp "$WORK"/vkpost_"$VERSION"-1_*.deb "$OUT/"
ls -l "$OUT"/*.deb
