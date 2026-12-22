#!/usr/bin/env bash
# Writes the files for Flathub's org.freedesktop.Platform.VulkanLayer.vkPost repository for a release tag:
# the manifest of this folder with the release's git tag and commit as source (instead of this checkout),
# the metainfo, flathub.json and a README for Flatpak users.
#
#   flatpak/make-flathub-submission.sh v0.6.1 [output folder, default: flathub-submission]
#
# After the first submission, Flathub's bot opens a pull request for every new vkPost release by itself
# (x-checker-data in the manifest).
set -euo pipefail

TAG="${1:?usage: $0 <release tag, e.g. v0.6.1> [output folder]}"
OUT="${2:-flathub-submission}"
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ID=org.freedesktop.Platform.VulkanLayer.vkPost

COMMIT="$(git -C "$HERE" rev-parse --verify --quiet "$TAG^{commit}")" || {
    echo "error: tag $TAG not found, run 'git fetch --tags' first" >&2
    exit 1
}
# releases before the layer manifests got the full library path can't be loaded from a Flatpak extension
if ! git -C "$HERE" show "$TAG:config/vkPost.json.in" | grep -q '@library_path@'; then
    echo "error: $TAG is older than the Flatpak support, use a newer release" >&2
    exit 1
fi
VERSION="${TAG#v}"
if ! grep -q "<release version=\"$VERSION\"" "$HERE/$ID.metainfo.xml"; then
    echo "warning: $ID.metainfo.xml has no <release version=\"$VERSION\"> entry" >&2
fi

mkdir -p "$OUT"
awk -v tag="$TAG" -v commit="$COMMIT" '
    # the comment at the top describes building the checkout
    NR == 1, /^id:/ {
        if ($0 ~ /^id:/) {
            print "# vkPost as a Flatpak extension, 64 and 32-bit. Made from flatpak/" FILENAME_BASE " in"
            print "# https://github.com/KowabungaOfficial/vkPost by flatpak/make-flathub-submission.sh"
            print
        }
        next
    }
    # the source of both vkPost modules: the checkout becomes the release
    /^      - type: dir$/ {
        print "      - type: git"
        print "        url: https://github.com/KowabungaOfficial/vkPost.git"
        print "        tag: " tag
        print "        commit: " commit
        print "        x-checker-data:"
        print "          type: git"
        print "          tag-pattern: ^v([\\d.]+)$"
        print "          is-main-source: true"
        skipping = 1
        next
    }
    skipping && /^        / { next }
    { skipping = 0; print }
' FILENAME_BASE="$ID.yml" "$HERE/$ID.yml" > "$OUT/$ID.yml"

cp "$HERE/$ID.metainfo.xml" "$HERE/flathub.json" "$OUT/"

cat > "$OUT/README.md" <<'EOF'
# org.freedesktop.Platform.VulkanLayer.vkPost

[vkPost](https://github.com/KowabungaOfficial/vkPost) for Flatpak apps such as Steam (`com.valvesoftware.Steam`) and Faugus Launcher (`io.github.Faugus.faugus-launcher`), for 64 and 32-bit games.

Below, `$APP_ID` is the ID of the Flatpak app, e.g. `com.valvesoftware.Steam`.

## Enable vkPost
For one game in Steam, add this to the game's launch options:
```ini
ENABLE_VKPOST=1 %command%
```

For every game of an app:
```bash
flatpak override --user --env=ENABLE_VKPOST=1 $APP_ID
```

## Config
Without a config of your own, vkPost uses its default settings (CAS sharpening). Your own config goes into the app's config folder, changes apply while the game is running:
```bash
mkdir -p ~/.var/app/$APP_ID/config/vkPost
curl -L https://raw.githubusercontent.com/KowabungaOfficial/vkPost/main/config/vkPost.conf -o ~/.var/app/$APP_ID/config/vkPost/vkPost.conf
```

ReShade shaders, textures and LUTs must be in a folder the app can read, e.g. inside `~/.var/app/$APP_ID/`.

Everything else: [vkPost's README](https://github.com/KowabungaOfficial/vkPost#readme).
EOF
echo "wrote $OUT/ for $TAG ($COMMIT)"
