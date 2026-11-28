#!/bin/bash
set -euo pipefail

cd -- "$(dirname -- "${BASH_SOURCE[0]}")"

universal=0
release_sign="${KEYBOARDCLEAN_RELEASE:-0}"
for arg in "$@"; do
    case "$arg" in
        --universal) universal=1 ;;
        --release)
            universal=1
            release_sign=1
            ;;
        -h|--help)
            cat <<'EOF'
Usage: ./build.sh [--universal] [--release]

  --universal  Build a Universal Binary (arm64 + x86_64).
  --release    Build Universal Binary signed with Developer ID Application,
               Hardened Runtime (--options runtime), and secure timestamp.
EOF
            exit 0
            ;;
        *)
            printf 'Unknown option: %s\n' "$arg" >&2
            exit 1
            ;;
    esac
done

signing_identity="${KEYBOARDCLEAN_SIGN_IDENTITY:-}"
if [[ "$release_sign" == "1" ]]; then
    if [[ -z "$signing_identity" ]]; then
        signing_identity="$(security find-identity -v -p codesigning 2>/dev/null \
            | sed -n 's/^[[:space:]]*[0-9]*)[[:space:]]*\([0-9A-F]\{40\}\)[[:space:]]*"Developer ID Application:.*$/\1/p' \
            | head -n 1)"
    fi
    if [[ -z "$signing_identity" || "$signing_identity" == "-" ]]; then
        cat >&2 <<'EOF'
error: --release requires a Developer ID Application signing identity.
Install a "Developer ID Application" certificate in your Keychain or set KEYBOARDCLEAN_SIGN_IDENTITY.
EOF
        exit 1
    fi
elif [[ -z "$signing_identity" && -r .keyboardclean-signing-identity ]]; then
    signing_identity="$(tr -d '[:space:]' < .keyboardclean-signing-identity)"
fi

build_args=(--configuration release)
if [[ "$universal" == "1" ]]; then
    build_args+=(--arch arm64 --arch x86_64)
fi

bin_dir="$(swift build "${build_args[@]}" --show-bin-path)"
swift build "${build_args[@]}"

app="$PWD/dist/KeyboardClean.app"
staging="$(mktemp -d "$PWD/.build/keyboardclean.XXXXXX")"
trap 'rm -rf -- "$staging"' EXIT

bundle="$staging/KeyboardClean.app"
mkdir -p "$bundle/Contents/MacOS" "$bundle/Contents/Resources" "$PWD/dist"
install -m 755 "$bin_dir/KeyboardClean" "$bundle/Contents/MacOS/KeyboardClean"
install -m 644 Info.plist "$bundle/Contents/Info.plist"
install -m 644 assets/icon/AppIcon.icns "$bundle/Contents/Resources/AppIcon.icns"
install -m 644 assets/icon/AppIconLocked.icns "$bundle/Contents/Resources/AppIconLocked.icns"
plutil -lint "$bundle/Contents/Info.plist"

if [[ "$release_sign" == "1" ]]; then
    codesign --force --sign "$signing_identity" --options runtime --timestamp "$bundle"
else
    codesign --force --sign "${signing_identity:--}" --timestamp=none "$bundle"
fi
codesign --verify --deep --strict "$bundle"

rm -rf -- "$app"
mv -- "$bundle" "$app"
printf 'Built %s\n' "$app"
