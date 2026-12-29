#!/usr/bin/env bash
# Makes the source rpm of vkPost from this checkout, for COPR (.copr/Makefile) or "rpmbuild --rebuild".
#
# usage: packaging/rpm/build-srpm.sh [OUTDIR]
# A commit after a release gets the version <version>^<date>.git<commit>: newer than that release, older than the next.
set -euo pipefail

OUT="$(realpath -m "${1:-packages}")"
SRC="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
VERSION="$(sed -n "s/^ *version: '\([^']*\)'.*/\1/p" "$SRC/meson.build" | head -n1)"
RPMVERSION="$VERSION"
if git -C "$SRC" rev-parse --git-dir >/dev/null 2>&1 \
    && ! git -C "$SRC" describe --exact-match --tags --match "v$VERSION" HEAD >/dev/null 2>&1; then
    RPMVERSION="$VERSION^$(git -C "$SRC" log -1 --format=%cd --date=format:%Y%m%d).git$(git -C "$SRC" rev-parse --short=8 HEAD)"
fi

TOP="$(mktemp -d)"
trap 'rm -rf "$TOP"' EXIT
mkdir -p "$TOP/SOURCES" "$TOP/SPECS" "$OUT"
tar -C "$SRC" --exclude=./.git --exclude='./build*' --exclude=./packages --exclude=./debian --exclude=./site \
    --exclude=./decky --exclude=./flatpak --transform "s,^\.,vkPost-$RPMVERSION," \
    -czf "$TOP/SOURCES/vkPost-$RPMVERSION.tar.gz" .
sed -e "s/^Version:.*/Version:        $RPMVERSION/" "$SRC/packaging/rpm/vkpost.spec" >"$TOP/SPECS/vkpost.spec"
rpmbuild --define "_topdir $TOP" --define "_srcrpmdir $OUT" -bs "$TOP/SPECS/vkpost.spec"
ls -l "$OUT"/vkpost-*.src.rpm
