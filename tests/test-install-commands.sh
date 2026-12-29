#!/usr/bin/env bash
# Runs an install command of README.md, as it is there, in a clean system, and checks that the newest release is
# installed. As root in a container of the system; the command runs as a user with sudo, and the questions of the
# package managers are answered with yes.
#
# usage: tests/test-install-commands.sh arch | fedora | opensuse | debian | installer | flatpak | gentoo
#   RELEASES_JSON=FILE   the answer of https://api.github.com/repos/KowabungaOfficial/vkPost/releases, for CI, whose
#                        shared addresses GitHub limits; the commands get it instead of asking GitHub
#   INSTALL_SH=FILE      this install.sh for the installer's command, instead of the main branch's
set -euo pipefail

NAME="${1:?usage: $0 arch | fedora | opensuse | debian | installer | flatpak | gentoo}"
SRC="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
API="https://api.github.com/repos/KowabungaOfficial/vkPost/releases"
INSTALLER="https://raw.githubusercontent.com/KowabungaOfficial/vkPost/main/install.sh"

# the block after the comment with the command's name, without the comment and the fences
COMMAND="$(sed -n "/^<!-- install-command: $NAME -->\$/,/^\`\`\`\$/p" "$SRC/README.md" | sed '1,2d;$d')"
[ -n "$COMMAND" ] || { echo "README.md has no install-command $NAME" >&2; exit 1; }

# what the command expects of the system (sudo, curl or wget), and yes to the package manager's questions
case "$NAME" in
    arch)
        # like a system with Steam: up to date, with multilib
        printf '\n[multilib]\nInclude = /etc/pacman.d/mirrorlist\n' >>/etc/pacman.conf
        pacman -Syu --noconfirm --needed sudo curl diffutils
        mkdir -p /usr/local/bin
        printf '#!/bin/sh\nexec /usr/bin/pacman --noconfirm "$@"\n' >/usr/local/bin/pacman
        ;;
    fedora)
        dnf -y install sudo curl
        echo "assumeyes=True" >>/etc/dnf/dnf.conf
        ;;
    opensuse)
        zypper --non-interactive install sudo curl
        mkdir -p /usr/local/bin
        printf '#!/bin/sh\nexec /usr/bin/zypper --non-interactive "$@"\n' >/usr/local/bin/zypper
        ;;
    debian | installer | flatpak)
        apt-get update
        packages="sudo wget ca-certificates"
        [ "$NAME" = debian ] || packages="sudo curl ca-certificates file"
        [ "$NAME" != flatpak ] || packages+=" flatpak"
        # shellcheck disable=SC2086 # a list of packages
        DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends $packages
        echo 'APT::Get::Assume-Yes "true";' >/etc/apt/apt.conf.d/90yes
        if [ "$NAME" = flatpak ]; then
            # shellcheck disable=SC2016 # the script's own variables
            printf '#!/bin/sh\n[ "$1" = install ] || exec /usr/bin/flatpak "$@"\nshift\nexec /usr/bin/flatpak install -y "$@"\n' \
                >/usr/local/bin/flatpak
        fi
        ;;
    gentoo)
        # the Gentoo repository when there is none, and binary packages without their signatures (no keys in a container)
        [ -d /var/db/repos/gentoo/profiles ] || emerge-webrsync --quiet
        for conf in /etc/portage/binrepos.conf/*.conf; do
            [ -f "$conf" ] && sed -i 's/verify-signature = true/verify-signature = false/' "$conf"
        done
        # shellcheck disable=SC2016 # make.conf's own variable
        echo 'FEATURES="${FEATURES} getbinpkg -binpkg-request-signature -sandbox -usersandbox -ipc-sandbox -network-sandbox -pid-sandbox"' >>/etc/portage/make.conf
        echo 'EMERGE_DEFAULT_OPTS="--quiet-build=y"' >>/etc/portage/make.conf
        emerge --oneshot app-admin/sudo dev-vcs/git
        # emerge --ask only asks in a terminal: it gets one, and yes
        # shellcheck disable=SC2016 # the script's own variables
        printf '#!/bin/sh\n{ echo y; echo y; echo y; } | script -qec "/usr/bin/emerge $*" /dev/null\n' >/usr/local/bin/emerge
        ;;
    *)
        echo "no test for $NAME" >&2
        exit 1
        ;;
esac
chmod +x /usr/local/bin/pacman /usr/local/bin/zypper /usr/local/bin/flatpak /usr/local/bin/emerge 2>/dev/null || true
id player >/dev/null 2>&1 || useradd -m player
mkdir -p /etc/sudoers.d
{
    echo "player ALL=(ALL) NOPASSWD: ALL"
    echo 'Defaults secure_path="/usr/local/bin:/usr/local/sbin:/usr/bin:/usr/sbin:/bin:/sbin"'
    echo 'Defaults env_keep += "http_proxy https_proxy no_proxy HTTP_PROXY HTTPS_PROXY NO_PROXY"'
} >/etc/sudoers.d/player

# curl and wget that give the saved list of releases and this checkout's installer, and get everything else as always
if [ -n "${RELEASES_JSON:-}" ] || [ -n "${INSTALL_SH:-}" ]; then
    mkdir -p /opt/answers
    [ -z "${RELEASES_JSON:-}" ] || cp "$RELEASES_JSON" /opt/answers/releases.json
    [ -z "${INSTALL_SH:-}" ] || cp "$INSTALL_SH" /opt/answers/install.sh
    chmod -R a+rX /opt/answers
    for tool in curl wget; do
        real="$(command -v "$tool")" || continue
        cat >"/usr/local/bin/$tool" <<SHIM
#!/bin/sh
for argument in "\$@"; do
    case "\$argument" in
        $API) [ ! -f /opt/answers/releases.json ] || exec cat /opt/answers/releases.json ;;
        $INSTALLER) [ ! -f /opt/answers/install.sh ] || exec cat /opt/answers/install.sh ;;
    esac
done
exec $real "\$@"
SHIM
        chmod +x "/usr/local/bin/$tool"
    done
fi

echo "=== $NAME: the command of README.md"
echo "$COMMAND"
echo "==="
printf '%s\n' "$COMMAND" >/tmp/install-command
chmod a+r /tmp/install-command
as_player() { sudo -H -u player bash -c "cd; $1"; }
as_player "bash /tmp/install-command"
if [ "$NAME" != gentoo ]; then
    echo "=== once more, as an update"
    as_player "bash /tmp/install-command"
fi

# the newest release that has the files of this system (the same question the commands ask; while a release is being made
# its files come one after the other)
case "$NAME" in
    arch) asset=Arch-64bit ;;
    fedora | opensuse) asset=Fedora-openSUSE-64bit ;;
    debian) asset=Debian-Ubuntu-64bit ;;
    *) asset=SteamDeck-Linux ;;
esac
if [ -f /opt/answers/releases.json ]; then
    releases="$(cat /opt/answers/releases.json)"
else
    releases="$(as_player "$(command -v curl >/dev/null && echo "curl -fsSL" || echo "wget -qO-") $API")"
fi
version="$(grep -o "releases/download/v[0-9.]*/vkPost-[^\"]*-$asset" <<<"$releases" | head -n1 | sed 's|.*/v\([0-9.]*\)/.*|\1|')"

problems=""
has() { for file in "$@"; do [ -e "$file" ] || problems+=" no $file;"; done; }
case "$NAME" in
    arch)
        installed="$(pacman -Q vkpost lib32-vkpost)"
        has /usr/lib/libvkpost.so /usr/lib32/libvkpost.so /etc/vkPost.conf /usr/bin/vkpost
        [ "$(grep -c " $version-" <<<"$installed")" = 2 ] || problems+=" installed: $installed;"
        ;;
    fedora | opensuse)
        installed="$(rpm -q vkpost vkpost-32bit)" || true
        has /usr/lib64/libvkpost.so /usr/lib/libvkpost.so /etc/vkPost.conf /usr/bin/vkpost
        [ "$(grep -c -- "-$version-" <<<"$installed")" = 2 ] || problems+=" installed: $installed;"
        ;;
    debian)
        # shellcheck disable=SC2016 # dpkg-query's own variables
        installed="$(dpkg-query -W -f '${Package}:${Architecture} ${Version}\n' 'vkpost*')"
        has /usr/lib/x86_64-linux-gnu/libvkpost.so /usr/lib/i386-linux-gnu/libvkpost.so /etc/vkPost.conf /usr/bin/vkpost
        [ "$(grep -c " $version-" <<<"$installed")" = 2 ] || problems+=" installed: $installed;"
        ;;
    installer)
        home=/home/player
        has "$home/.local/bin/vkpost" "$home/.config/vkPost/vkPost.conf" "$home/.local/lib/vkpost/libvkpost.so" \
            "$home/.local/lib32/vkpost/libvkpost.so"
        grep -q "version='$version'" "$home/.local/bin/vkpost" || problems+=" the launcher isn't of $version;"
        ;;
    flatpak)
        installed="$(as_player "flatpak list --user --columns=application,version,branch")"
        grep -q "VulkanLayer.vkPost" <<<"$installed" || problems+=" installed: $installed;"
        ;;
    gentoo)
        has /usr/lib64/libvkpost.so /usr/lib/libvkpost.so /etc/vkPost.conf /usr/bin/vkpost
        ls -d /var/db/pkg/media-libs/vkpost-[0-9]*
        ;;
esac
if [ -n "$problems" ]; then
    echo "FAIL  $NAME (the newest release: $version):$problems"
    exit 1
fi
echo "PASS  $NAME: vkPost $version"
