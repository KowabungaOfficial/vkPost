#!/bin/sh
# Renames the packages in a folder from the names the build tools give them to the names they have in a release,
# which say what they're for: vkPost-<version>-<system>-64bit/32bit.<type>, e.g. vkPost-0.9.0-Debian-Ubuntu-64bit.deb.
# Package managers go by what's in a package, not by its file name, so the renamed files install the same way.
#
# usage: packaging/release-names.sh <folder>
#   vkpost-<v>-1-x86_64.pkg.tar.zst         -> vkPost-<v>-Arch-64bit.pkg.tar.zst
#   lib32-vkpost-<v>-1-x86_64.pkg.tar.zst   -> vkPost-<v>-Arch-32bit.pkg.tar.zst
#   vkpost_<v>-1_amd64.deb                  -> vkPost-<v>-Debian-Ubuntu-64bit.deb
#   vkpost_<v>-1_i386.deb                   -> vkPost-<v>-Debian-Ubuntu-32bit.deb
#   vkpost-<v>-1.fc44.x86_64.rpm            -> vkPost-<v>-Fedora-openSUSE-64bit.rpm
#   vkpost-32bit-<v>-1.fc44.i686.rpm        -> vkPost-<v>-Fedora-openSUSE-32bit.rpm
# Files that already have their release name are left alone; any other file is an error.
set -eu

folder="${1:?usage: packaging/release-names.sh <folder>}"
here="$(cd "$(dirname "$0")" && pwd)"
version="$(sed -n "s/^ *version: '\([^']*\)'.*/\1/p" "$here/../meson.build" | head -n1)"
[ -n "$version" ] || { echo "no version in meson.build" >&2; exit 1; }

renamed=0
for file in "$folder"/*; do
    [ -f "$file" ] || continue
    name="$(basename "$file")"
    case "$name" in
        "vkPost-$version-"*) continue ;;
        lib32-vkpost-"$version"-*-x86_64.pkg.tar.zst) new="Arch-32bit.pkg.tar.zst" ;;
        vkpost-"$version"-*-x86_64.pkg.tar.zst) new="Arch-64bit.pkg.tar.zst" ;;
        vkpost_"$version"-*_amd64.deb) new="Debian-Ubuntu-64bit.deb" ;;
        vkpost_"$version"-*_i386.deb) new="Debian-Ubuntu-32bit.deb" ;;
        vkpost-32bit-"$version"-*.i686.rpm) new="Fedora-openSUSE-32bit.rpm" ;;
        vkpost-"$version"-*.x86_64.rpm) new="Fedora-openSUSE-64bit.rpm" ;;
        *) echo "$name: not a vkPost $version package" >&2; exit 1 ;;
    esac
    [ ! -e "$folder/vkPost-$version-$new" ] || { echo "two packages for vkPost-$version-$new" >&2; exit 1; }
    mv "$file" "$folder/vkPost-$version-$new"
    echo "$name -> vkPost-$version-$new"
    renamed=$((renamed + 1))
done
[ "$renamed" -gt 0 ] || ls "$folder"/vkPost-"$version"-* >/dev/null 2>&1 || { echo "no packages in $folder" >&2; exit 1; }
