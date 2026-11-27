#!/bin/bash
set -euo pipefail

cd -- "$(dirname -- "${BASH_SOURCE[0]}")"
signing_identity="${KEYBOARDCLEAN_SIGN_IDENTITY:-}"
if [[ -z "$signing_identity" && -r .keyboardclean-signing-identity ]]; then
    signing_identity="$(cat .keyboardclean-signing-identity)"
fi

bin_dir="$(swift build --configuration release --show-bin-path)"
swift build --configuration release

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
codesign --force --sign "${signing_identity:--}" --timestamp=none "$bundle"
codesign --verify --strict "$bundle"

rm -rf -- "$app"
mv -- "$bundle" "$app"
printf 'Built %s\n' "$app"
