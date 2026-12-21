#!/usr/bin/env bash
# Check that an unpacked AutoRemix release folder loads without the build tree.
#
#   tools/verify_bundle.sh <unpacked-dir> [forbidden-path ...]
#
# Linux:  every plugin binary has RUNPATH exactly $ORIGIN, ldd finds every
#         library (ONNX Runtime from inside the bundle), and OpenSSL is not a
#         direct dependency.
# macOS:  no load command or LC_RPATH points outside the bundle (@rpath /
#         @loader_path / system paths only), and every bundle's signature
#         verifies.
# Any path given as forbidden-path (e.g. the build workspace) must not appear.
set -euo pipefail

dir=$1
shift
forbidden=("$@")
fail=0
err() { echo "FAIL: $*" >&2; fail=1; }

check_forbidden() {   # <file> <text>
    for f in "${forbidden[@]+"${forbidden[@]}"}"; do
        if grep -qF "$f" <<<"$2"; then err "$1 references $f"; fi
    done
}

case "$(uname -s)" in
Linux)
    bins=(
        "$dir/AutoRemix.vst3/Contents/x86_64-linux/AutoRemix.so"
        "$dir/AutoRemix.lv2/libAutoRemix.so"
        "$dir/Standalone/AutoRemix"
    )
    for b in "${bins[@]}"; do
        [ -f "$b" ] || { err "missing $b"; continue; }
        dyn=$(readelf -d "$b")
        runpath=$(sed -n 's/.*(RUNPATH).*\[\(.*\)\]/\1/p' <<<"$dyn")
        [ "$runpath" = '$ORIGIN' ] || err "$b RUNPATH is '$runpath', want \$ORIGIN"
        grep -q '(RPATH)' <<<"$dyn" && err "$b has a DT_RPATH"
        grep -qE 'NEEDED.*\[(libssl|libcrypto)' <<<"$dyn" && err "$b links OpenSSL directly"
        deps=$(ldd "$b")
        grep -q 'not found' <<<"$deps" && err "$b: $(grep 'not found' <<<"$deps" | tr -s ' ')"
        ort=$(grep 'libonnxruntime' <<<"$deps" | awk '{print $3}')
        case "$ort" in
            "$(cd "$(dirname "$b")" && pwd)"/*) ;;
            *) err "$b loads ONNX Runtime from '$ort', not from its own folder" ;;
        esac
        check_forbidden "$b" "$dyn$deps"
        echo "ok  $b"
    done
    ;;
Darwin)
    while IFS= read -r -d '' b; do
        file "$b" | grep -q 'Mach-O' || continue
        loads=$(otool -L "$b")
        rpaths=$(otool -l "$b" | awk '/LC_RPATH/{getline; getline; print $2}')
        while read -r lib _; do
            case "$lib" in
                @rpath/*|@loader_path/*|@executable_path/*|/usr/lib/*|/System/*|"") ;;
                *) err "$b loads $lib" ;;
            esac
        # Dependency lines are indented; the others are headers ("<file>:" or,
        # for universal binaries, "<file> (architecture arm64):").
        done < <(grep -E '^[[:space:]]' <<<"$loads")
        while read -r rp; do
            case "$rp" in @loader_path*|@executable_path*|"") ;; *) err "$b has LC_RPATH $rp" ;; esac
        done <<<"$rpaths"
        check_forbidden "$b" "$loads$rpaths"
        echo "ok  $b"
    done < <(find "$dir" -type f \( -path '*/Contents/MacOS/*' -o -path '*/Contents/Frameworks/*' -o -name '*.so' -o -name '*.dylib' \) -print0)
    for bundle in "$dir"/*.vst3 "$dir"/*.component "$dir"/*.app; do
        [ -e "$bundle" ] || continue
        codesign --verify --deep --strict "$bundle" || err "signature of $bundle"
    done
    ;;
*)
    echo "unsupported OS" >&2
    exit 2
    ;;
esac

exit $fail
