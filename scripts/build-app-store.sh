#!/bin/bash
set -euo pipefail

cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.."

universal=0
for arg in "$@"; do
    case "$arg" in
        --universal) universal=1 ;;
        -h|--help)
            cat <<'EOF'
Usage: ./scripts/build-app-store.sh [--universal]

Builds the standalone, strictly sandboxed Mac App Store edition
("KeyboardClean Screen Care.app") from AppStore/Package.swift (macOS 14+).

Environment variables:
  KEYBOARDCLEAN_MAS_APP_PATH       Output .app path (default: dist/app-store/KeyboardClean Screen Care.app)
  KEYBOARDCLEAN_MAS_SIGN_IDENTITY  Optional signing identity (defaults to ad-hoc "-" for local verification)
  KEYBOARDCLEAN_MAS_ENTITLEMENTS   Optional entitlements plist (default: Entitlements/KeyboardCleanScreenCare.entitlements)
EOF
            exit 0
            ;;
        *)
            printf 'Unknown option: %s\n' "$arg" >&2
            exit 1
            ;;
    esac
done

app="${KEYBOARDCLEAN_MAS_APP_PATH:-$PWD/dist/app-store/KeyboardClean Screen Care.app}"
signing_identity="${KEYBOARDCLEAN_MAS_SIGN_IDENTITY:--}"
entitlements="${KEYBOARDCLEAN_MAS_ENTITLEMENTS:-$PWD/Entitlements/KeyboardCleanScreenCare.entitlements}"
scratch="$PWD/.build/app-store-spm"

build_args=(--package-path "$PWD/AppStore" --scratch-path "$scratch" --configuration release)
if [[ "$universal" == "1" ]]; then
    build_args+=(--arch arm64 --arch x86_64)
fi

swift build "${build_args[@]}"
bin_dir="$(swift build "${build_args[@]}" --show-bin-path)"

staging="$(mktemp -d "$PWD/.build/mas-stage.XXXXXX")"
trap 'rm -rf -- "$staging"' EXIT

bundle="$staging/KeyboardClean Screen Care.app"
mkdir -p "$bundle/Contents/MacOS" "$bundle/Contents/Resources" "$(dirname -- "$app")"

install -m 755 "$bin_dir/KeyboardCleanScreenCare" "$bundle/Contents/MacOS/KeyboardCleanScreenCare"
install -m 644 Resources/AppStore/Info.plist "$bundle/Contents/Info.plist"
install -m 644 Resources/AppStore/PrivacyInfo.xcprivacy "$bundle/Contents/Resources/PrivacyInfo.xcprivacy"
for loc in en zh-Hans; do
    ditto "Resources/AppStore/${loc}.lproj" "$bundle/Contents/Resources/${loc}.lproj"
done

# Compile Asset Catalog (Assets.car + AppIcon.icns) when Xcode actool is available
if xcrun --find actool >/dev/null 2>&1 && [[ -f assets/icon/AppIcon.png ]]; then
    xcassets="$staging/Assets.xcassets"
    iconset="$xcassets/AppIcon.appiconset"
    mkdir -p "$iconset"
    for spec in "16:16x16:1x" "32:16x16:2x" "32:32x32:1x" "64:32x32:2x" \
                "128:128x128:1x" "256:128x128:2x" "256:256x256:1x" "512:256x256:2x" \
                "512:512x512:1x" "1024:512x512:2x"; do
        px="${spec%%:*}"
        rest="${spec#*:}"
        pt="${rest%%:*}"
        scale="${rest#*:}"
        fname="icon_${pt}@${scale}.png"
        sips -z "$px" "$px" assets/icon/AppIcon.png --out "$iconset/$fname" >/dev/null
    done
    cat > "$iconset/Contents.json" <<'JSON'
{
  "images": [
    { "idiom": "mac", "size": "16x16", "scale": "1x", "filename": "icon_16x16@1x.png" },
    { "idiom": "mac", "size": "16x16", "scale": "2x", "filename": "icon_16x16@2x.png" },
    { "idiom": "mac", "size": "32x32", "scale": "1x", "filename": "icon_32x32@1x.png" },
    { "idiom": "mac", "size": "32x32", "scale": "2x", "filename": "icon_32x32@2x.png" },
    { "idiom": "mac", "size": "128x128", "scale": "1x", "filename": "icon_128x128@1x.png" },
    { "idiom": "mac", "size": "128x128", "scale": "2x", "filename": "icon_128x128@2x.png" },
    { "idiom": "mac", "size": "256x256", "scale": "1x", "filename": "icon_256x256@1x.png" },
    { "idiom": "mac", "size": "256x256", "scale": "2x", "filename": "icon_256x256@2x.png" },
    { "idiom": "mac", "size": "512x512", "scale": "1x", "filename": "icon_512x512@1x.png" },
    { "idiom": "mac", "size": "512x512", "scale": "2x", "filename": "icon_512x512@2x.png" }
  ],
  "info": { "version": 1, "author": "xcode" }
}
JSON
    cat > "$xcassets/Contents.json" <<'JSON'
{ "info": { "version": 1, "author": "xcode" } }
JSON
    xcrun actool "$xcassets" \
        --compile "$bundle/Contents/Resources" \
        --platform macosx \
        --minimum-deployment-target 14.0 \
        --app-icon AppIcon \
        --output-partial-info-plist "$staging/assetcatalog.plist" >/dev/null
fi

if [[ ! -f "$bundle/Contents/Resources/AppIcon.icns" ]]; then
    install -m 644 assets/icon/AppIcon.icns "$bundle/Contents/Resources/AppIcon.icns"
fi

plutil -lint "$bundle/Contents/Info.plist"
plutil -lint "$bundle/Contents/Resources/PrivacyInfo.xcprivacy"

sign_flags=(--force --sign "$signing_identity" --identifier "com.dearamy.KeyboardClean.mas" --entitlements "$entitlements")
if [[ "$signing_identity" != "-" ]]; then
    sign_flags+=(--options runtime --timestamp)
else
    sign_flags+=(--timestamp=none)
fi
codesign "${sign_flags[@]}" "$bundle"
codesign --verify --deep --strict "$bundle"

rm -rf -- "$app"
mv -- "$bundle" "$app"
printf 'Built %s\n' "$app"
