#!/usr/bin/env bash
# Makes the source package of vkPost for an Ubuntu release, to upload to a Launchpad PPA, which builds the .debs.
#
# usage: packaging/ppa/build-source.sh SERIES [REVISION] [--no-sign]
#   SERIES     the Ubuntu release, e.g. noble (24.04) or questing (25.10); Ubuntu 24.04 and newer (meson 0.62)
#   REVISION   1 (default), 2 ... for another upload of the same version to the same release
#   --no-sign  without signing, to try it (Launchpad only takes signed uploads)
# needs: devscripts, debhelper, dpkg-dev; DEBFULLNAME and DEBEMAIL of the GPG key that signs it (Launchpad knows the key)
#
# Then upload it: dput ppa:LAUNCHPAD_NAME/vkpost /tmp/vkpost-ppa-.../vkpost_<version>-1ppa<revision>~<series>_source.changes
# (the path is printed at the end). Each release of Ubuntu needs its own upload.
set -euo pipefail

SERIES="${1:-}"
REVISION=1
SIGN=(-sa)
shift || true
for arg in "$@"; do
    case "$arg" in
        --no-sign) SIGN=(-sa -us -uc) ;;
        [0-9]*) REVISION="$arg" ;;
        *) echo "unknown argument: $arg" >&2; exit 2 ;;
    esac
done
case "$SERIES" in
    "" | -*) echo "usage: $0 SERIES [REVISION] [--no-sign]   (e.g. noble)" >&2; exit 2 ;;
esac

SRC="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
VERSION="$(sed -n "s/^ *version: '\([^']*\)'.*/\1/p" "$SRC/meson.build" | head -n1)"
# above the Debian package of the same version (1.2.0-1), below the next release's; ~SERIES sorts the releases of Ubuntu
DEBVERSION="$VERSION-1ppa$REVISION~$SERIES"
NAME="${DEBFULLNAME:-$(sed -n 's/^Maintainer: *\(.*\) <.*/\1/p' "$SRC/packaging/debian/control")}"
EMAIL="${DEBEMAIL:-$(sed -n 's/^Maintainer: .*<\(.*\)>/\1/p' "$SRC/packaging/debian/control")}"

OUT="$(mktemp -d /tmp/vkpost-ppa-XXXXXX)"
# the source without the build folders and the packaging of other systems, as the upstream tarball
mkdir "$OUT/vkpost-$VERSION"
tar -C "$SRC" --exclude=./.git --exclude='./build*' --exclude=./packages --exclude=./debian --exclude=./site \
    --exclude=./decky --exclude=./flatpak -cf - . | tar -C "$OUT/vkpost-$VERSION" -xf -
tar -C "$OUT" -czf "$OUT/vkpost_$VERSION.orig.tar.gz" "vkpost-$VERSION"

cd "$OUT/vkpost-$VERSION"
cp -R packaging/debian debian
# this upload's entry on top of the package's changelog
{
    printf 'vkpost (%s) %s; urgency=medium\n\n' "$DEBVERSION" "$SERIES"
    printf '  * vkPost %s for Ubuntu %s, see CHANGELOG.md.\n\n' "$VERSION" "$SERIES"
    printf ' -- %s <%s>  %s\n\n' "$NAME" "$EMAIL" "$(date -R)"
    cat packaging/debian/changelog
} >debian/changelog

dpkg-buildpackage -S -d "${SIGN[@]}"

echo
ls -1 "$OUT"/vkpost_"$DEBVERSION"*
echo
echo "upload: dput ppa:LAUNCHPAD_NAME/vkpost $OUT/vkpost_${DEBVERSION}_source.changes"
