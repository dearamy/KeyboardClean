#!/bin/bash
set -euo pipefail

cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.."

universal=0
debug=0
for arg in "$@"; do
    case "$arg" in
        --debug) debug=1 ;;
        --universal) universal=1 ;;
        -h|--help)
            cat <<'EOF'
Usage: ./scripts/build-app-store.sh [--debug] [--universal]

Builds the standalone, strictly sandboxed Mac App Store edition
("KeyboardClean Screen Care.app") from AppStore/Package.swift (macOS 14+).

Options:
  --debug      Build a fast incremental Debug binary for local iteration.
  --universal  Build a Universal Binary (arm64 + x86_64).

Environment variables:
  KEYBOARDCLEAN_MAS_APP_PATH       Output .app path (default: dist/app-store/KeyboardClean Screen Care.app)
  KEYBOARDCLEAN_MAS_SIGN_IDENTITY  Optional signing identity (defaults to ad-hoc "-" for local verification)
  KEYBOARDCLEAN_MAS_ENTITLEMENTS   Optional entitlements plist (default: Entitlements/KeyboardCleanScreenCare.entitlements)
  KEYBOARDCLEAN_CODESIGN_TIMEOUT   Seconds before codesign fails fast (default: 30 ad-hoc, 60 cert; 0 disables)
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
config="release"
if [[ "$debug" == "1" ]]; then
    config="debug"
fi
if [[ "$config" == "release" && "$universal" == "0" ]]; then
    scratch="$PWD/.build/app-store-spm"
elif [[ "$config" == "release" ]]; then
    scratch="$PWD/.build/app-store-spm-universal"
elif [[ "$universal" == "0" ]]; then
    scratch="$PWD/.build/app-store-spm-debug"
else
    scratch="$PWD/.build/app-store-spm-debug-universal"
fi
actool_cache="$PWD/.build/app-store-actool-cache"

build_args=(--package-path "$PWD/AppStore" --scratch-path "$scratch" --configuration "$config")
if [[ "$universal" == "1" ]]; then
    build_args+=(--arch arm64 --arch x86_64)
fi

swift build "${build_args[@]}"

swift_bin="$(xcrun --find swift 2>/dev/null || command -v swift)"
swift_mtime="$(stat -f '%m' "$swift_bin" 2>/dev/null || echo 0)"
bin_cache_key="${PWD}|${swift_bin}|${swift_mtime}|${build_args[*]}"
bin_cache_file="$scratch/.bin-path-${config}-u${universal}.cache"
bin_dir=""
if [[ -r "$bin_cache_file" ]]; then
    cached_key="$(sed -n '1p' "$bin_cache_file")"
    cached_dir="$(sed -n '2p' "$bin_cache_file")"
    if [[ "$cached_key" == "$bin_cache_key" && -n "$cached_dir" && -x "$cached_dir/KeyboardCleanScreenCare" ]]; then
        bin_dir="$cached_dir"
    fi
fi
if [[ -z "$bin_dir" ]]; then
    bin_dir="$(swift build "${build_args[@]}" --show-bin-path)"
    mkdir -p "$scratch"
    printf '%s\n%s\n' "$bin_cache_key" "$bin_dir" > "$bin_cache_file"
fi

staging="$(mktemp -d "$PWD/.build/mas-stage.XXXXXX")"
cleanup() { rm -rf -- "${staging:-}"; }
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM

bundle="$staging/KeyboardClean Screen Care.app"
mkdir -p "$bundle/Contents/MacOS" "$bundle/Contents/Resources" "$(dirname -- "$app")"

install -m 755 "$bin_dir/KeyboardCleanScreenCare" "$bundle/Contents/MacOS/KeyboardCleanScreenCare"
install -m 644 Resources/AppStore/Info.plist "$bundle/Contents/Info.plist"
install -m 644 Resources/AppStore/PrivacyInfo.xcprivacy "$bundle/Contents/Resources/PrivacyInfo.xcprivacy"
for loc in en zh-Hans; do
    ditto "Resources/AppStore/${loc}.lproj" "$bundle/Contents/Resources/${loc}.lproj"
done

# Compile Asset Catalog (Assets.car + AppIcon.icns) when Xcode actool is available, cached by AppIcon.png hash
if actool_bin="$(xcrun --find actool 2>/dev/null)" && [[ -f assets/icon/AppIcon.png ]]; then
    actool_mtime="$(stat -f '%m' "$actool_bin" 2>/dev/null || echo 0)"
    icon_sha="$(shasum -a 256 assets/icon/AppIcon.png | awk '{print $1}')"
    actool_key="v1|14.0|${actool_bin}|${actool_mtime}|${icon_sha}"

    if [[ -r "$actool_cache/key.txt" && "$(cat "$actool_cache/key.txt")" == "$actool_key" && -f "$actool_cache/Assets.car" ]]; then
        install -m 644 "$actool_cache/Assets.car" "$bundle/Contents/Resources/Assets.car"
        if [[ -f "$actool_cache/AppIcon.icns" ]]; then
            install -m 644 "$actool_cache/AppIcon.icns" "$bundle/Contents/Resources/AppIcon.icns"
        fi
    else
        xcassets="$staging/Assets.xcassets"
        iconset="$xcassets/AppIcon.appiconset"
        actool_out="$staging/actool-out"
        mkdir -p "$iconset" "$actool_out"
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
        "$actool_bin" "$xcassets" \
            --compile "$actool_out" \
            --platform macosx \
            --minimum-deployment-target 14.0 \
            --app-icon AppIcon \
            --output-partial-info-plist "$staging/assetcatalog.plist" >/dev/null

        if [[ -f "$actool_out/Assets.car" ]]; then
            install -m 644 "$actool_out/Assets.car" "$bundle/Contents/Resources/Assets.car"
            mkdir -p "$actool_cache"
            rm -f "$actool_cache/key.txt" "$actool_cache/Assets.car" "$actool_cache/AppIcon.icns"
            install -m 644 "$actool_out/Assets.car" "$actool_cache/Assets.car"
            if [[ -f "$actool_out/AppIcon.icns" ]]; then
                install -m 644 "$actool_out/AppIcon.icns" "$bundle/Contents/Resources/AppIcon.icns"
                install -m 644 "$actool_out/AppIcon.icns" "$actool_cache/AppIcon.icns"
            fi
            printf '%s\n' "$actool_key" > "$actool_cache/key.txt"
        fi
    fi
fi

if [[ ! -f "$bundle/Contents/Resources/AppIcon.icns" ]]; then
    install -m 644 assets/icon/AppIcon.icns "$bundle/Contents/Resources/AppIcon.icns"
fi

plutil -lint "$bundle/Contents/Info.plist"
plutil -lint "$bundle/Contents/Resources/PrivacyInfo.xcprivacy"

run_codesign() {
    local timeout_sec="$1"
    shift
    if [[ "$timeout_sec" =~ ^[0-9]+$ ]] && (( timeout_sec > 0 )) && command -v python3 >/dev/null 2>&1; then
        set +e
        python3 - "$timeout_sec" "$@" <<'PY'
import subprocess, sys
timeout = int(sys.argv[1])
cmd = sys.argv[2:]
try:
    res = subprocess.run(cmd, timeout=timeout)
    sys.exit(res.returncode)
except subprocess.TimeoutExpired:
    sys.exit(124)
PY
        local status=$?
        set -e
        if [[ "$status" -eq 124 ]]; then
            cat >&2 <<EOF
error: codesign timed out after ${timeout_sec}s.
Check for a Keychain SecurityAgent prompt waiting for GUI approval (grant codesign "Always Allow"),
or network latency on Apple's timestamp server; override with KEYBOARDCLEAN_CODESIGN_TIMEOUT.
EOF
            exit 124
        fi
        return "$status"
    fi
    "$@"
}

sign_flags=(--force --sign "$signing_identity" --identifier "com.dearamy.KeyboardClean.mas" --entitlements "$entitlements")
if [[ "$signing_identity" != "-" ]]; then
    sign_flags+=(--options runtime --timestamp)
    codesign_timeout="${KEYBOARDCLEAN_CODESIGN_TIMEOUT:-60}"
else
    sign_flags+=(--timestamp=none)
    codesign_timeout="${KEYBOARDCLEAN_CODESIGN_TIMEOUT:-30}"
fi
run_codesign "$codesign_timeout" codesign "${sign_flags[@]}" "$bundle"
codesign --verify --deep --strict "$bundle"

rm -rf -- "$app"
mv -- "$bundle" "$app"
printf 'Built %s\n' "$app"
