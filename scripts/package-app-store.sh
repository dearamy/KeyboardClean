#!/bin/bash
set -euo pipefail

cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.."

: "${KEYBOARDCLEAN_STORE_APP_IDENTITY:?Set an 'Apple Distribution' or '3rd Party Mac Developer Application' signing identity}"
: "${KEYBOARDCLEAN_STORE_INSTALLER_IDENTITY:?Set a '3rd Party Mac Developer Installer' signing identity}"
: "${KEYBOARDCLEAN_STORE_PROFILE:?Set the path to the Mac App Store distribution .provisionprofile}"

stage="$PWD/dist/app-store"
work="$PWD/.build/app-store-signing"
mkdir -p "$stage" "$work"

python3 - "$PWD" "$KEYBOARDCLEAN_STORE_PROFILE" "$work/entitlements.plist" <<'PY'
import datetime, plistlib, subprocess, sys
from pathlib import Path

def require(cond, msg):
    if not cond:
        raise SystemExit(f"PACKAGE FAILED: {msg}")

root, profile_path, out_path = Path(sys.argv[1]), Path(sys.argv[2]), Path(sys.argv[3])
profile = plistlib.loads(
    subprocess.check_output(["security", "cms", "-D", "-i", str(profile_path)], stderr=subprocess.DEVNULL)
)
now_utc = datetime.datetime.now(datetime.timezone.utc).replace(tzinfo=None)
require(profile["ExpirationDate"] > now_utc, "Provisioning profile expired")
require(
    not profile.get("ProvisionsAllDevices") and not profile.get("ProvisionedDevices"),
    "An App Store distribution profile is required",
)
pe = profile["Entitlements"]
require(
    not pe.get("get-task-allow") and not pe.get("com.apple.security.get-task-allow"),
    "Development profiles cannot be submitted to the Mac App Store",
)
team = "6VK366N25L"
require(team in profile["TeamIdentifier"], f"Profile team mismatch: {profile['TeamIdentifier']}")
app_keys = [k for k in ("com.apple.application-identifier", "application-identifier") if k in pe]
require(
    len(app_keys) == 1 and pe[app_keys[0]] == f"{team}.com.dearamy.KeyboardClean.mas",
    f"Provisioning profile App ID must uniquely be {team}.com.dearamy.KeyboardClean.mas (found {app_keys})",
)
app_key = app_keys[0]
desired = plistlib.loads((root / "Entitlements/KeyboardCleanScreenCare.entitlements").read_bytes())
desired[app_key] = pe[app_key]
desired["com.apple.developer.team-identifier"] = team
out_path.write_bytes(plistlib.dumps(desired))
PY

app="$stage/KeyboardClean Screen Care.app"
KEYBOARDCLEAN_MAS_APP_PATH="$app" \
KEYBOARDCLEAN_MAS_SIGN_IDENTITY="$KEYBOARDCLEAN_STORE_APP_IDENTITY" \
KEYBOARDCLEAN_MAS_ENTITLEMENTS="$work/entitlements.plist" \
    ./scripts/build-app-store.sh --universal

cp "$KEYBOARDCLEAN_STORE_PROFILE" "$app/Contents/embedded.provisionprofile"
codesign --force --options runtime --timestamp \
    --sign "$KEYBOARDCLEAN_STORE_APP_IDENTITY" \
    --identifier "com.dearamy.KeyboardClean.mas" \
    --entitlements "$work/entitlements.plist" \
    "$app"

python3 scripts/verify-app-store.py --distribution "$app"

version="$(/usr/libexec/PlistBuddy -c 'Print :CFBundleShortVersionString' "$app/Contents/Info.plist")"
pkg="$stage/KeyboardClean-Screen-Care-${version}-AppStore.pkg"
rm -f -- "$pkg"

productbuild --component "$app" /Applications \
    --sign "$KEYBOARDCLEAN_STORE_INSTALLER_IDENTITY" \
    "$pkg"

pkgutil --check-signature "$pkg"
python3 - "$pkg" <<'PY'
import re, subprocess, sys
sig = subprocess.check_output(["pkgutil", "--check-signature", sys.argv[1]], text=True)
if not re.search(r"3rd Party Mac Developer Installer:.*\(6VK366N25L\)", sig):
    raise SystemExit(
        f"PACKAGE FAILED: Installer signature must use 3rd Party Mac Developer Installer (6VK366N25L):\n{sig}"
    )
PY

printf 'Ready for Transporter / App Store Connect: %s\n' "$pkg"
