#!/bin/sh
# Builds the Decky plugin as Decky Loader installs it from a zip file: vkPost-Decky-Plugin.zip in the current folder (the
# version of meson.build is in its package.json), with the folder vkPost/ holding the frontend (dist/index.js), the backend (main.py),
# plugin.json, package.json and the license. Needs Node.js and pnpm.
set -eu
here="$(cd "$(dirname "$0")" && pwd)"
out="$(pwd)"
version="$(sed -n "s/^ *version: '\([^']*\)'.*/\1/p" "$here/../meson.build" | head -n1)"
[ -n "$version" ] || { echo "no version in meson.build" >&2; exit 1; }

cd "$here"
pnpm install --frozen-lockfile
pnpm run build

stage="$(mktemp -d)"
trap 'rm -rf "$stage"' EXIT
mkdir -p "$stage/vkPost/dist"
cp dist/index.js "$stage/vkPost/dist/"
cp main.py plugin.json README.md "$stage/vkPost/"
cp ../LICENSE "$stage/vkPost/"
# the version Decky shows is the one of package.json
python3 - "$stage/vkPost/package.json" "$version" <<'EOF'
import json, sys
package = json.load(open("package.json"))
package["version"] = sys.argv[2]
json.dump(package, open(sys.argv[1], "w"), indent=2)
EOF

zip="$out/vkPost-Decky-Plugin.zip"
rm -f "$zip"
(cd "$stage" && find vkPost -type f | sort | zip -q -X "$zip" -@)
echo "$zip"
