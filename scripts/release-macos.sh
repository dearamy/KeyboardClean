#!/bin/bash
set -euo pipefail

cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.."

skip_notarize=0
ad_hoc_dry_run=0
version_override=""

while [[ $# -gt 0 ]]; do
    case "$1" in
        --skip-notarize)
            skip_notarize=1
            shift
            ;;
        --dry-run-local)
            skip_notarize=1
            ad_hoc_dry_run=1
            shift
            ;;
        --version)
            version_override="${2:?missing value for --version}"
            shift 2
            ;;
        -h|--help)
            cat <<'EOF'
Usage: ./scripts/release-macos.sh [--version X.Y.Z] [--skip-notarize] [--dry-run-local]

Builds a Universal Binary KeyboardClean.app signed with Developer ID Application
(Hardened Runtime + secure timestamp), packages a drag-to-Applications DMG,
notarizes and staples it with Apple notarytool, and writes a .sha256 checksum.

Environment variables:
  KEYBOARDCLEAN_SIGN_IDENTITY   Optional Developer ID Application SHA-1 or name
                                (auto-detected from Keychain if omitted).

  Notarization credentials (choose one):
    1) KEYBOARDCLEAN_NOTARY_PROFILE   Keychain profile from `xcrun notarytool store-credentials`
    2) APPLE_API_KEY_PATH, APPLE_API_KEY_ID, APPLE_API_ISSUER_ID
    3) APPLE_ID, APPLE_APP_PASSWORD, APPLE_TEAM_ID
EOF
            exit 0
            ;;
        *)
            printf 'Unknown option: %s\n' "$1" >&2
            exit 1
            ;;
    esac
done

version="${version_override:-$(/usr/libexec/PlistBuddy -c 'Print :CFBundleShortVersionString' Info.plist)}"
version="${version#v}"

printf '==> Running swift test\n'
swift test

if [[ "$ad_hoc_dry_run" == "1" ]]; then
    printf '==> Dry-run: building Universal Binary with local signing\n'
    ./build.sh --universal
    signing_identity=""
else
    signing_identity="${KEYBOARDCLEAN_SIGN_IDENTITY:-}"
    if [[ -z "$signing_identity" ]]; then
        signing_identity="$(security find-identity -v -p codesigning 2>/dev/null \
            | sed -n 's/^[[:space:]]*[0-9]*)[[:space:]]*\([0-9A-F]\{40\}\)[[:space:]]*"Developer ID Application:.*$/\1/p' \
            | head -n 1)"
    fi
    if [[ -z "$signing_identity" ]]; then
        cat >&2 <<'EOF'
error: No "Developer ID Application" certificate found in Keychain.
Create and install a "Developer ID Application" certificate in Xcode (Settings -> Accounts -> Manage Certificates)
or Apple Developer Portal, then re-run ./scripts/release-macos.sh.
EOF
        exit 1
    fi
    printf '==> Building Universal Binary signed with Developer ID (%s)\n' "$signing_identity"
    KEYBOARDCLEAN_SIGN_IDENTITY="$signing_identity" ./build.sh --release
fi

app="$PWD/dist/KeyboardClean.app"
dmg_name="KeyboardClean-${version}-macOS.dmg"
dmg="$PWD/dist/${dmg_name}"
dmg_stage="$(mktemp -d "$PWD/.build/dmg-stage.XXXXXX")"
trap 'rm -rf -- "$dmg_stage"' EXIT

cp -R "$app" "$dmg_stage/KeyboardClean.app"
ln -s /Applications "$dmg_stage/Applications"

rm -f -- "$dmg" "${dmg}.sha256"
printf '==> Creating %s\n' "$dmg_name"
hdiutil create \
    -volname "KeyboardClean ${version}" \
    -srcfolder "$dmg_stage" \
    -ov \
    -format UDZO \
    "$dmg"

if [[ -n "$signing_identity" ]]; then
    printf '==> Signing %s\n' "$dmg_name"
    codesign --force --sign "$signing_identity" --timestamp "$dmg"
    codesign --verify --verbose=2 "$dmg"
fi

if [[ "$skip_notarize" == "0" ]]; then
    notary_args=(submit "$dmg" --wait)
    if [[ -n "${KEYBOARDCLEAN_NOTARY_PROFILE:-}" ]]; then
        notary_args+=(--keychain-profile "$KEYBOARDCLEAN_NOTARY_PROFILE")
    elif [[ -n "${APPLE_API_KEY_PATH:-}" && -n "${APPLE_API_KEY_ID:-}" && -n "${APPLE_API_ISSUER_ID:-}" ]]; then
        notary_args+=(--key "$APPLE_API_KEY_PATH" --key-id "$APPLE_API_KEY_ID" --issuer "$APPLE_API_ISSUER_ID")
    elif [[ -n "${APPLE_ID:-}" && -n "${APPLE_APP_PASSWORD:-}" && -n "${APPLE_TEAM_ID:-}" ]]; then
        notary_args+=(--apple-id "$APPLE_ID" --password "$APPLE_APP_PASSWORD" --team-id "$APPLE_TEAM_ID")
    else
        cat >&2 <<'EOF'
error: Missing Apple notarization credentials.
Set KEYBOARDCLEAN_NOTARY_PROFILE, or APPLE_API_KEY_PATH/APPLE_API_KEY_ID/APPLE_API_ISSUER_ID,
or APPLE_ID/APPLE_APP_PASSWORD/APPLE_TEAM_ID (or pass --skip-notarize).
EOF
        exit 1
    fi

    printf '==> Submitting %s to Apple Notarization service\n' "$dmg_name"
    xcrun notarytool "${notary_args[@]}"

    printf '==> Stapling notarization ticket to %s\n' "$dmg_name"
    xcrun stapler staple "$dmg"
    xcrun stapler validate "$dmg"
    spctl -a -t open --context context:primary-signature -v "$dmg"
fi

(
    cd "$PWD/dist"
    shasum -a 256 "$dmg_name" > "${dmg_name}.sha256"
)

printf '==> Ready: %s\n' "$dmg"
cat "${dmg}.sha256"
