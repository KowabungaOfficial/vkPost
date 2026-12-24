#!/usr/bin/env bash
# Compares what vkPost bundles or pins with the newest upstream versions and prints a Markdown list of what is out of
# date (nothing when everything is current). Used by .github/workflows/updates.yml, which keeps an issue about it.
# Needs git and network access to GitHub. GitHub Actions versions are kept up to date by Dependabot instead.
set -uo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/../.."

UPDATES=""
ERRORS=""
note() { UPDATES+="- $1"$'\n'; }
problem() { ERRORS+="- $1"$'\n'; }

# newest_tag <repository URL> <tag regex>: the highest matching tag
newest_tag() {
    git ls-remote --tags --refs "$1" 2>/dev/null | sed 's|.*refs/tags/||' | grep -E "$2" | sort -V | tail -n 1
}

# ReShade FX compiler (src/reshade)
current="$(sed -n 's/^ReShade FX \([0-9.]*\).*/\1/p' src/reshade/VERSION | head -n1)"
latest="$(newest_tag https://github.com/crosire/reshade '^v[0-9]+\.[0-9]+\.[0-9]+$')"
if [ -z "$latest" ] || [ -z "$current" ]; then
    problem "couldn't compare ReShade (bundled: ${current:-?}, newest: ${latest:-?})"
elif [ "$(printf '%s\n%s\n' "$current" "${latest#v}" | sort -V | tail -n1)" != "$current" ]; then
    note "**ReShade** ${latest#v} is out, src/reshade has $current: https://github.com/crosire/reshade/releases/tag/$latest"
fi

# SPIR-V headers (src/reshade)
current="$(grep -o 'vulkan-sdk-[0-9.]*[0-9]' src/reshade/VERSION | head -n1)"
latest="$(newest_tag https://github.com/KhronosGroup/SPIRV-Headers '^vulkan-sdk-[0-9]+\.[0-9]+\.[0-9]+\.[0-9]+$')"
if [ -z "$latest" ] || [ -z "$current" ]; then
    problem "couldn't compare the SPIR-V headers (bundled: ${current:-?}, newest: ${latest:-?})"
elif [ "$latest" != "$current" ] && [ "$(printf '%s\n%s\n' "$current" "$latest" | sort -V | tail -n1)" = "$latest" ]; then
    note "**SPIR-V headers** $latest is out, src/reshade has $current"
fi

# the Vulkan API version in the layer's manifest (meson.build)
current="$(sed -n "s/^vulkan_api_version = '\\(.*\\)'/\\1/p" meson.build)"
latest="$(newest_tag https://github.com/KhronosGroup/Vulkan-Headers '^v[0-9]+\.[0-9]+\.[0-9]+$')"
if [ -z "$latest" ] || [ -z "$current" ]; then
    problem "couldn't compare the Vulkan headers (manifest: ${current:-?}, newest: ${latest:-?})"
elif [ "$(printf '%s\n%s\n' "$current" "${latest#v}" | sort -V | tail -n1)" != "$current" ]; then
    note "**Vulkan headers** ${latest#v} are out, the layer's manifest says $current (vulkan_api_version in meson.build)"
fi

# stb (src/stb): the version in the first line of each header. stb_image_resize2.h has its own repository since 2.52.
stb="$(mktemp -d)"
git clone -q --depth 1 https://github.com/nothings/stb "$stb/stb" 2>/dev/null || problem "couldn't get stb"
git clone -q --depth 1 https://github.com/nothings/stb_image_resize "$stb/stb_image_resize" 2>/dev/null ||
    problem "couldn't get stb_image_resize"
for header in src/stb/*.h; do
    name="$(basename "$header")"
    current="$(head -n1 "$header" | grep -o ' v[0-9.]*[0-9]' | tr -d ' ')"
    upstream=""
    for candidate in "$stb/stb_image_resize/$name" "$stb/stb/$name"; do
        [ -f "$candidate" ] && { upstream="$candidate"; break; }
    done
    if [ -z "$upstream" ]; then
        if [ -f "$stb/stb/deprecated/$name" ]; then
            note "**stb** moved $name to deprecated/; see its first lines for where it's maintained now"
        else
            problem "stb doesn't have $name any more"
        fi
        continue
    fi
    latest="$(head -n1 "$upstream" | grep -o ' v[0-9.]*[0-9]' | tr -d ' ')"
    if [ "$current" != "$latest" ]; then
        note "**stb** $name ${latest:-?} is out, src/stb has ${current:-?}"
    fi
done
rm -rf "$stb"

# the ReShade shader collections `vkpost shaders` downloads and the tests run, pinned in src/vkpost.in
# ("<name> <owner/repository> <branch or -> <commit> <description>" lines between "cat <<'EOF'" and "EOF")
while read -r name repository branch commit _; do
    url="https://github.com/$repository"
    ref=HEAD
    [ "$branch" = - ] || ref="refs/heads/$branch"
    head="$(git ls-remote "$url" "$ref" 2>/dev/null | head -n1 | cut -f1)"
    if [ -z "$head" ]; then
        problem "couldn't check $url ($ref)"
    elif [ "$head" != "$commit" ]; then
        note "**Shaders** $name ($url) has new commits (${ref#refs/heads/}: ${head:0:12}, vkPost uses ${commit:0:12}): $url/compare/$commit...$head"
    fi
done < <(sed -n '/^collections()/,/^}/p' src/vkpost.in | sed -n "/<<'EOF'/,/^EOF/p" | sed '1d;$d')

if [ -n "$UPDATES" ]; then
    printf '%s' "$UPDATES"
fi
if [ -n "$ERRORS" ]; then
    printf '\nCouldn'"'"'t check:\n%s' "$ERRORS"
fi
