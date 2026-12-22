#!/usr/bin/env bash
# Builds the .rpm packages vkpost (x86_64) and vkpost-32bit (i686, for 32-bit games), as root in a Fedora container, e.g.:
#   docker run --rm -v "$PWD:/src:ro" -v "$PWD/packages:/out" -w /src fedora:44 packaging/build-rpm.sh /out
# Built on the older of the two supported Fedora releases, they install on both.
set -euo pipefail

OUT="$(realpath -m "${1:-packages}")"
SRC="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
VERSION="$(sed -n "s/^ *version: '\([^']*\)'.*/\1/p" "$SRC/meson.build" | head -n1)"

# the libraries in both architectures (the i686 ones for the 32-bit package), with everything their pkg-config files
# refer to; each with its architecture, because given "name" and "name.i686" dnf can install only the i686 one
LIBS="glibc-devel libgcc libatomic libstdc++-devel libX11-devel libxcb-devel libXau-devel libXdmcp-devel
      wayland-devel libffi-devel libxkbcommon-devel"
# shellcheck disable=SC2046
dnf -y install rpm-build gcc-c++ meson glslang vulkan-headers xorg-x11-proto-devel tar gzip \
    $(for lib in $LIBS; do echo "$lib.x86_64 $lib.i686"; done)

TOP="$(mktemp -d)"
mkdir -p "$TOP/SOURCES" "$TOP/SPECS"
tar -C "$SRC" --exclude=./.git --exclude='./build*' --exclude=./packages --exclude=./debian \
    --transform "s,^\.,vkPost-$VERSION," -czf "$TOP/SOURCES/vkPost-$VERSION.tar.gz" .
# the version of meson.build, also for builds between releases; the %changelog is updated when releasing
sed -e "s/^Version:.*/Version:        $VERSION/" "$SRC/packaging/rpm/vkpost.spec" > "$TOP/SPECS/vkpost.spec"

# shows the end of meson's log when a build fails
meson_log() {
    find "$TOP/BUILD" -name meson-log.txt -newer "$TOP/SPECS/vkpost.spec" -exec tail -n 60 {} \;
    exit 1
}
rpmbuild --define "_topdir $TOP" -bb "$TOP/SPECS/vkpost.spec" || meson_log
# the i686 libraries are installed above; rpmbuild would look for them among the x86_64 ones
rpmbuild --define "_topdir $TOP" --define "name_suffix -32bit" -bb --target i686 --nodeps "$TOP/SPECS/vkpost.spec" || meson_log

mkdir -p "$OUT"
cp "$TOP"/RPMS/*/vkpost-"$VERSION"-*.rpm "$TOP"/RPMS/*/vkpost-32bit-"$VERSION"-*.rpm "$OUT/"
ls -l "$OUT"/*.rpm
