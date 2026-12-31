#!/usr/bin/env bash
# Installs vkPost for Flatpak apps: Steam, Faugus Launcher, Heroic, Lutris, Bottles and others, without root.
#
#   ./install-flatpak.sh                  install or update vkPost's extension, and set up the game launchers that are there
#   ./install-flatpak.sh org.example.App  ... and this app, too
#   ./install-flatpak.sh --uninstall      remove all of it again (your config is kept)
#
# The extension org.freedesktop.Platform.VulkanLayer.vkPost has everything, also the vkpost command. But a Flatpak app only
# finds commands in its own list of folders (PATH), and many can't read your files. So this adds the folder of the command to
# that list, and lets the apps read your ~/.config/vkPost (with the settings for single games) and your shaders. Afterwards
# it's the same as with vkPost from a package: vkpost %command% in Steam, vkpost as the wrapper or prefix in the others.
# These are normal settings of Flatpak for your user: "flatpak override --user --show <app>" and Flatseal show them.
#
# For tests: VKPOST_FLATPAK_BUNDLE=<file> installs this bundle instead of the newest release's.

# it's a bash script: started with sh (dash on Debian and Ubuntu), it starts itself again with bash
if [ -z "${BASH_VERSION:-}" ]; then
    if [ -f "$0" ] && command -v bash >/dev/null 2>&1; then
        exec bash "$0" "$@"
    fi
    echo "the vkPost installer needs bash: bash install-flatpak.sh (or curl ... | bash)" >&2
    exit 1
fi

set -euo pipefail

REPO="KowabungaOfficial/vkPost"
EXTENSION="org.freedesktop.Platform.VulkanLayer.vkPost"
COMMAND_DIR="/usr/lib/extensions/vulkan/vkPost/bin"
CONFIG_PERMISSION="xdg-config/vkPost:create"
DATA_PERMISSION="xdg-data/vkPost:ro"
: "${HOME:?HOME is not set}"

# launchers and programs that start games
LAUNCHERS=(
    com.valvesoftware.Steam
    io.github.Faugus.faugus-launcher
    com.heroicgameslauncher.hgl
    net.lutris.Lutris
    com.usebottles.bottles
    org.prismlauncher.PrismLauncher
    io.itch.itch
    org.libretro.RetroArch
)

ACTION="install"
APPS=()
while [ $# -gt 0 ]; do
    case "$1" in
        --uninstall) ACTION="uninstall" ;;
        -h | --help)
            sed -n '2,15p' "$0" | sed 's/^# \{0,1\}//'
            exit 0
            ;;
        -*)
            echo "unknown option: $1" >&2
            exit 1
            ;;
        *.*.*) APPS+=("$1") ;;
        *)
            echo "$1 isn't the ID of a Flatpak app (like com.valvesoftware.Steam; flatpak list --app shows them)" >&2
            exit 1
            ;;
    esac
    shift
done

command -v flatpak >/dev/null 2>&1 || { echo "flatpak isn't installed" >&2; exit 1; }

installed() { flatpak info "$1" >/dev/null 2>&1; }

# app_setting <app> <group> <key>: from the app's own metadata, without what the user has changed
app_setting() {
    flatpak info --show-metadata "$1" 2>/dev/null | setting "$2" "$3"
}
# user_setting <app> <group> <key>: what the user has changed (or this script)
user_setting() {
    flatpak override --user --show "$1" 2>/dev/null | setting "$2" "$3"
}
# setting <group> <key>: from a key file on the standard input
setting() {
    awk -v group="[$1]" -v key="$2" '
        /^\[/ { inside = ($0 == group); next }
        inside && index($0, key "=") == 1 && !found { print substr($0, length(key) + 2); found = 1 }'
}

# without <list> <separator> <entry>: the list without this entry
without() {
    local entry result=""
    while IFS= read -r entry; do
        [ -n "$entry" ] && [ "$entry" != "$3" ] && result+="${result:+$2}$entry"
    done < <(printf '%s' "$1" | tr "$2" '\n'; echo)
    printf '%s' "$result"
}
contains() { case "$2$1$2" in *"$2$3$2"*) return 0 ;; *) return 1 ;; esac; }

set_up() {
    local app="$1" own changed path folder folders config shared=""
    # the folders of commands: the app's own ones (also those that an update of it has added), the user's, and vkPost's
    own="$(app_setting "$app" Environment PATH)"
    own="${own:-/app/bin:/usr/bin}"
    changed="$(user_setting "$app" Environment PATH)"
    path="$(without "${changed:-$own}" : "$COMMAND_DIR")"
    while IFS= read -r folder; do
        [ -z "$folder" ] || contains "$path" : "$folder" || path+=":$folder"
    done < <(printf '%s' "$own" | tr : '\n'; echo)
    flatpak override --user --env=PATH="$path:$COMMAND_DIR" "$app"

    # the config: many launchers can read the home folder already. One that has a config of its own keeps it
    folders="$(app_setting "$app" Context filesystems);$(user_setting "$app" Context filesystems)"
    config="$HOME/.var/app/$app/config/vkPost"
    if contains "$folders" ';' home || contains "$folders" ';' host; then
        :
    elif contains "$folders" ';' "$CONFIG_PERMISSION" || contains "$folders" ';' xdg-config/vkPost; then
        :
    elif [ -e "$config/vkPost.conf" ] || [ -d "$config/apps" ]; then
        shared=" (it keeps its own config in $config)"
    else
        # (Flatpak leaves out a folder that isn't there)
        mkdir -p "${XDG_DATA_HOME:-$HOME/.local/share}/vkPost"
        flatpak override --user --filesystem="$CONFIG_PERMISSION" --filesystem="$DATA_PERMISSION" "$app"
    fi
    # the extension is for one version of the freedesktop runtime, which the app's has to be based on
    if [ -n "${BRANCH:-}" ] && ! timeout 60 flatpak run --command="$COMMAND_DIR/vkpost" "$app" --version >/dev/null 2>&1; then
        waiting+=("$app")
        return 0
    fi
    echo "  $app$shared"
}

# takes the settings away again. Flatpak itself can only add settings or remove all of them, so this edits its file
take_down() {
    local app="$1" file own path
    file="${FLATPAK_USER_DIR:-${XDG_DATA_HOME:-$HOME/.local/share}/flatpak}/overrides/$app"
    [ -f "$file" ] || return 0
    grep -qF -e "$COMMAND_DIR" -e "xdg-config/vkPost" "$file" || return 0
    own="$(app_setting "$app" Environment PATH)"
    path="$(without "$(user_setting "$app" Environment PATH)" : "$COMMAND_DIR")"
    [ "$path" != "${own:-/app/bin:/usr/bin}" ] || path=""
    awk -v path="$path" -v config="$CONFIG_PERMISSION" -v data="$DATA_PERMISSION" '
        function flush() { if (group != "" && lines != "") printf "%s%s\n%s", (printed++ ? "\n" : ""), group, lines; lines = "" }
        /^\[/ { flush(); group = $0; next }
        /^$/ { next }
        group == "[Environment]" && /^PATH=/ { if (path != "") lines = lines "PATH=" path "\n"; next }
        group == "[Context]" && /^filesystems=/ {
            count = split(substr($0, 13), entries, ";"); kept = ""
            for (i = 1; i <= count; i++) if (entries[i] != "" && entries[i] != config && entries[i] != data) kept = kept entries[i] ";"
            if (kept != "") lines = lines "filesystems=" kept "\n"
            next
        }
        { lines = lines $0 "\n" }
        END { flush() }' "$file" >"$file.vkpost-new"
    if [ -s "$file.vkpost-new" ]; then
        # (into the same file: it may be a link)
        cat "$file.vkpost-new" >"$file"
        rm -f "$file.vkpost-new"
    else
        rm -f "$file.vkpost-new" "$file"
    fi
    echo "  $app"
}

if [ "$ACTION" = uninstall ]; then
    echo "Removing vkPost from:"
    for app in "${LAUNCHERS[@]}" ${APPS[@]+"${APPS[@]}"}; do take_down "$app"; done
    if flatpak info --user "$EXTENSION" >/dev/null 2>&1; then
        flatpak uninstall --user --noninteractive "$EXTENSION"
    fi
    echo "Done. Your config in ~/.config/vkPost is kept."
    exit 0
fi

if [ "$(uname -m)" != x86_64 ]; then
    echo "vkPost's Flatpak extension is for x86_64 computers (64 and 32-bit games)" >&2
    exit 1
fi

FOLDER="$(mktemp -d)"
trap 'rm -rf "$FOLDER"' EXIT
if [ -n "${VKPOST_FLATPAK_BUNDLE:-}" ]; then
    cp "$VKPOST_FLATPAK_BUNDLE" "$FOLDER/vkPost.flatpak"
else
    command -v curl >/dev/null 2>&1 || { echo "curl isn't installed" >&2; exit 1; }
    # the newest release that has it (it takes some minutes after a release until it's there)
    url="$(curl -fsSL "https://api.github.com/repos/$REPO/releases" | grep -o 'https://[^"]*Flatpak\.flatpak' | head -n1 || true)"
    [ -n "$url" ] || { echo "no release found on https://github.com/$REPO/releases (is there a network connection?)" >&2; exit 1; }
    echo "Downloading ${url##*/}"
    curl -fsSL -o "$FOLDER/vkPost.flatpak" "$url"
fi
# (the version that is there already is an error for Flatpak)
if ! output="$(LC_ALL=C flatpak install --user --noninteractive --reinstall "$FOLDER/vkPost.flatpak" 2>&1)"; then
    case "$output" in
        *"already installed"*) output="This version is installed already" ;;
        *)
            printf '%s\n' "$output" >&2
            exit 1
            ;;
    esac
fi
printf '%s\n' "$output"
BRANCH="$(flatpak list --user --runtime --columns=application,branch | awk -v id="$EXTENSION" '$1 == id { print $2; exit }')"

echo
found=()
for app in "${LAUNCHERS[@]}"; do installed "$app" && found+=("$app"); done
for app in ${APPS[@]+"${APPS[@]}"}; do
    if installed "$app"; then found+=("$app"); else echo "$app isn't installed" >&2; fi
done
if [ ${#found[@]} = 0 ]; then
    echo "vkPost's extension is installed. There's no game launcher yet: run this again when you have installed one."
    exit 0
fi
echo "The vkpost command works in:"
waiting=()
for app in "${found[@]}"; do set_up "$app"; done
for app in ${waiting[@]+"${waiting[@]}"}; do
    echo "  not yet in $app: its runtime isn't based on freedesktop $BRANCH, which vkPost's extension is for. Update it with"
    echo "  \"flatpak update $app\", or wait for a newer version of it"
done
cat <<'EOF'

Close these apps completely and start them again. Then turn vkPost on for a game:
  Steam            Properties > Launch Options:            vkpost %command%
  Faugus Launcher  Launch Arguments:                       vkpost
  Heroic           Settings > Advanced > Wrapper:          vkpost
  Lutris           Configure > System options > Command prefix: vkpost
Your config is ~/.config/vkPost/vkPost.conf, settings for one game go into ~/.config/vkPost/apps/<game>.conf.
EOF
