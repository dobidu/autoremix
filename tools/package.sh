#!/usr/bin/env bash
# Assemble one AutoRemix release zip (Linux / macOS).
#
#   tools/package.sh <variant> <artefacts-dir> <version> <out-dir>
#
#   variant        linux | linux-gpu | macos | macos-gpu
#   artefacts-dir  build/plugin/AutoRemix_artefacts/Release
#   version        label used in the zip name (e.g. v5.0.0 or a commit sha)
#   out-dir        where AutoRemix-<variant>/ and the zip are written
#
# Each plugin format already carries its own ONNX Runtime libraries (see
# autoremix_bundle_ort in plugin/CMakeLists.txt); this script only copies the
# formats and the licence files. Symlinks are never followed into the zip.
set -euo pipefail

if [ $# -ne 4 ]; then
    sed -n '2,12p' "$0" >&2
    exit 2
fi

variant=$1
art=$2
version=$3
out=$4
root=$(cd "$(dirname "$0")/.." && pwd)
name="AutoRemix-${variant}"
dest="${out}/${name}"

rm -rf "$dest"
mkdir -p "$dest"

case "$variant" in
    linux*)
        cp -R "$art/VST3/AutoRemix.vst3" "$dest/"
        cp -R "$art/LV2/AutoRemix.lv2"   "$dest/"
        mkdir -p "$dest/Standalone"
        cp -R "$art/Standalone/." "$dest/Standalone/"
        ;;
    macos*)
        cp -R "$art/VST3/AutoRemix.vst3"      "$dest/"
        cp -R "$art/AU/AutoRemix.component"   "$dest/"
        cp -R "$art/LV2/AutoRemix.lv2"        "$dest/"
        cp -R "$art/Standalone/AutoRemix.app" "$dest/"
        ;;
    *)
        echo "unknown variant: $variant" >&2
        exit 2
        ;;
esac

cp "$root/README.md" "$root/LICENSE" "$root/THIRD_PARTY_NOTICES.md" "$dest/"
cp -R "$root/licenses" "$dest/"

(cd "$out" && rm -f "${name}-${version}.zip" && zip -qry "${name}-${version}.zip" "${name}")
echo "${out}/${name}-${version}.zip"
