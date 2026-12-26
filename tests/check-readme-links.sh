#!/bin/sh
# Checks the download links of the README files: a link to an older release has to work, and one to the release of
# this version (meson.build's) has to name a file that its release workflow attaches, published or not: its files are
# attached during the half hour after it's published, while this check runs in the same workflow.
# Needs curl and the network. Each file is asked for with its first byte: GitHub's download links refuse a HEAD request
# (curl -I) also for files that are there.
#
# usage: tests/check-readme-links.sh
set -eu

here="$(cd "$(dirname "$0")/.." && pwd)"
repository="https://github.com/KowabungaOfficial/vkPost"
version="$(sed -n "s/^ *version: '\([^']*\)'.*/\1/p" "$here/meson.build" | head -n1)"

# the files the release workflow attaches (.github/workflows/ci.yml)
release_file() {
    case "$1" in
        "vkPost-$version-Arch-64bit.pkg.tar.zst" | "vkPost-$version-Arch-32bit.pkg.tar.zst" | \
            "vkPost-$version-Debian-Ubuntu-64bit.deb" | "vkPost-$version-Debian-Ubuntu-32bit.deb" | \
            "vkPost-$version-Fedora-openSUSE-64bit.rpm" | "vkPost-$version-Fedora-openSUSE-32bit.rpm" | \
            "vkPost-$version-Flatpak.flatpak" | "vkPost-$version-SteamDeck-Linux.tar.gz" | \
            "vkPost-$version-Linux-ARM64.tar.gz" | "vkPost-$version-Decky-Plugin.zip" | SHA256SUMS) return 0 ;;
        *) return 1 ;;
    esac
}

problems=0
links="$(grep -ho "$repository/releases/download/v[0-9][^/ )\`\"]*/[^ )\`\"<>]*" "$here/README.md" "$here/decky/README.md" | sort -u)"
for link in $links; do
    tag="$(echo "$link" | sed "s|$repository/releases/download/\([^/]*\)/.*|\1|")"
    file="${link##*/}"
    if [ "$tag" = "v$version" ]; then
        if release_file "$file"; then
            echo "ok (this version's release has it): $link"
        else
            echo "wrong: $link (the $tag release won't have $file)"
            problems=$((problems + 1))
        fi
    elif curl -fsL -r 0-0 -o /dev/null --retry 2 "$repository/releases/tag/$tag"; then
        if curl -fsL -r 0-0 -o /dev/null --retry 2 "$link"; then
            echo "ok: $link"
        else
            echo "missing: $link ($tag has no $file)"
            problems=$((problems + 1))
        fi
    else
        echo "wrong: $link ($tag isn't released, and isn't this version, $version)"
        problems=$((problems + 1))
    fi
done
[ -n "$links" ] || { echo "no download links found"; exit 1; }
[ "$problems" -eq 0 ]
