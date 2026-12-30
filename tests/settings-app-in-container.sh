#!/usr/bin/env bash
# The settings app's tests (tests/settings_app_test.py) with a distribution's own GTK 4, libadwaita and Python, in a clean
# container of it. Runs as root, e.g.:
#   docker run --rm -v "$PWD:/src:ro" ubuntu:22.04 /src/tests/settings-app-in-container.sh
# Ubuntu 22.04 has the oldest ones the app works with (GTK 4.6, libadwaita 1.1), Arch the newest.
set -euo pipefail
. /etc/os-release
echo "== $PRETTY_NAME"
case " $ID ${ID_LIKE:-} " in
    *" debian "* | *" ubuntu "*)
        export DEBIAN_FRONTEND=noninteractive
        apt-get update -qq
        apt-get install -y -qq --no-install-recommends python3 python3-gi gir1.2-gtk-4.0 gir1.2-adw-1 xvfb dbus adwaita-icon-theme fonts-dejavu-core >/dev/null
        ;;
    *" fedora "*) dnf -y -q install python3 python3-gobject gtk4 libadwaita xorg-x11-server-Xvfb dbus-daemon >/dev/null ;;
    *" suse "* | *" opensuse "*)
        # (nothing there pulls in a font, and GTK crashes without any)
        zypper --non-interactive --quiet install dejavu-fonts python3 python3-gobject typelib-1_0-Gtk-4_0 typelib-1_0-Adw-1 xorg-x11-server-Xvfb dbus-1 dbus-1-daemon >/dev/null ;;
    *" arch "*) pacman -Sy --noconfirm --needed python python-gobject gtk4 libadwaita xorg-server-xvfb dbus >/dev/null ;;
    *) echo "unknown distribution: $ID" >&2; exit 1 ;;
esac
export DISPLAY=:99 GDK_BACKEND=x11 GSK_RENDERER=cairo GTK_A11Y=none XDG_RUNTIME_DIR=/tmp/runtime
mkdir -p -m 700 "$XDG_RUNTIME_DIR"
Xvfb "$DISPLAY" -screen 0 1280x960x24 >/dev/null 2>&1 &
XVFB_PID=$!
trap 'kill "$XVFB_PID" 2>/dev/null' EXIT
sleep 2
python3 -c 'import gi
gi.require_version("Gtk", "4.0")
gi.require_version("Adw", "1")
from gi.repository import Adw, Gtk
import sys
print("GTK %d.%d, libadwaita %d.%d, Python %s" % (Gtk.get_major_version(), Gtk.get_minor_version(), Adw.MAJOR_VERSION, Adw.MINOR_VERSION, sys.version.split()[0]))'
timeout 300 dbus-run-session -- python3 "$(dirname "$0")/settings_app_test.py" --window
