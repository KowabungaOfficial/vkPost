#!/bin/sh
# Checks the download links of the README files: a link to an older release has to work, and one to the release of
# this version (meson.build's) has to name a file that its release workflow attaches, published or not: its files are
# attached during the half hour after it's published, while this check runs in the same workflow.
# Also the install commands (the blocks after README.md's install-command comments): they find exactly the files of this
# version's release that they are for, have no version typed in that would go stale, and are the same on the website.
# tests/test-install-commands.sh runs them.
# Needs curl and the network. Each file is asked for with its first byte: GitHub's download links refuse a HEAD request
# (curl -I) also for files that are there.
#
# usage: tests/check-readme-links.sh
set -eu

here="$(cd "$(dirname "$0")/.." && pwd)"
repository="https://github.com/KowabungaOfficial/vkPost"
version="$(sed -n "s/^ *version: '\([^']*\)'.*/\1/p" "$here/meson.build" | head -n1)"

# the files the release workflow attaches (.github/workflows/ci.yml)
release_files="$(sed "s/^/vkPost-$version-/" <<EOF
Arch-32bit.pkg.tar.zst
Arch-64bit.pkg.tar.zst
Debian-Ubuntu-32bit.deb
Debian-Ubuntu-64bit.deb
Fedora-openSUSE-32bit.rpm
Fedora-openSUSE-64bit.rpm
Flatpak.flatpak
SteamDeck-Linux.tar.gz
Linux-ARM64.tar.gz
EOF
)
vkPost-Decky-Plugin.zip
SHA256SUMS"
release_file() { printf '%s\n' "$release_files" | grep -qxF -- "$1"; }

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

# the install commands
wrong() {
    echo "wrong: $1"
    problems=$((problems + 1))
}
# the website's commands, without HTML
website="$(sed 's/<[^>]*>//g; s/&lt;/</g; s/&gt;/>/g; s/&amp;/\&/g; s/^ *//' "$here/site/index.html")"
names="$(sed -n 's/^<!-- install-command: \([a-z]*\) -->$/\1/p' "$here/README.md")"
[ -n "$names" ] || wrong "README.md has no install-command comments"
for name in $names; do
    command="$(sed -n "/^<!-- install-command: $name -->\$/,/^\`\`\`\$/p" "$here/README.md" | sed '1,2d;$d')"
    [ -n "$command" ] || { wrong "$name: no command after the comment"; continue; }
    before="$problems"
    if printf '%s\n' "$command" | grep -q '[0-9]\.[0-9]*\.[0-9]'; then
        wrong "$name: a version is typed into the command"
    fi
    # what it greps out of GitHub's list of releases, tried on this version's files
    pattern="$(printf '%s\n' "$command" | sed -n "s/.*grep -om\([0-9]\) '\([^']*\)'.*/\1 \2/p")"
    # (Flatpak's is in its installer)
    [ "$name" != flatpak ] || pattern="$(sed -n "s/.*grep -o '\([^']*\)' | head -n\([0-9]\).*/\2 \1/p" "$here/install-flatpak.sh")"
    [ "$name" != flatpak ] || [ -n "$pattern" ] || wrong "$name: install-flatpak.sh doesn't look for a file any more"
    if [ -n "$pattern" ]; then
        found="$(printf '%s\n' "$release_files" | sed "s|.*|\"browser_download_url\": \"$repository/releases/download/v$version/&\"|" |
            grep -o -- "${pattern#* }" | sed 's|.*/||')"
        case "$name" in
            arch) expected="Arch-32bit.pkg.tar.zst Arch-64bit.pkg.tar.zst" ;;
            fedora | opensuse) expected="Fedora-openSUSE-32bit.rpm Fedora-openSUSE-64bit.rpm" ;;
            debian) expected="Debian-Ubuntu-32bit.deb Debian-Ubuntu-64bit.deb" ;;
            flatpak) expected="Flatpak.flatpak" ;;
            *) expected="" ;;
        esac
        # shellcheck disable=SC2086 # a list of names
        [ "$found" = "$(printf "vkPost-$version-%s\n" $expected)" ] || wrong "$name: finds $(echo "$found" | tr '\n' ' ')"
        # shellcheck disable=SC2086
        [ "${pattern%% *}" = "$(printf '%s\n' $expected | wc -l | tr -d ' ')" ] || wrong "$name: takes ${pattern%% *} files"
    fi
    # each of its lines, in the website's
    missing="$(printf '%s\n' "$command" | while IFS= read -r line; do
        printf '%s\n' "$website" | grep -qxF -- "$line" || printf '%s\n' "$line"
    done)"
    [ -z "$missing" ] || wrong "$name: not in site/index.html: $missing"
    [ "$problems" != "$before" ] || echo "ok: the install command for $name"
done
[ "$problems" -eq 0 ]
