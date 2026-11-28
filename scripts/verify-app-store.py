#!/usr/bin/env python3
"""Verify Mac App Store compliance for KeyboardClean Screen Care.app.

Checks code signature, strict App Sandbox entitlement allowlist per architecture,
Universal architecture & per-slice minOS 14.0 alignment, Mach-O executable inventory,
privacy manifest reason codes, encryption metadata, and guarantees zero private APIs
or global input-hook symbols exist in the bundle.

All checks raise SystemExit on failure (never relying on Python `assert`, so `-O`
optimization mode cannot disable verification).
"""
import argparse
import datetime
import hashlib
import json
import plistlib
import re
import subprocess
import tempfile
from pathlib import Path

EXPECTED_BUNDLE_ID = "com.dearamy.KeyboardClean.mas"
EXPECTED_TEAM = "6VK366N25L"
EXPECTED_MIN_OS = "14.0"

FORBIDDEN_TOKENS = [
    b"DFRFoundation",
    b"presentSystemModalTouchBar",
    b"dismissSystemModalTouchBar",
    b"TouchBarBridge",
    b"com.apple.screenIsLocked",
    b"CGEventTapCreate",
    b"CGEventTap",
    b"AXIsProcessTrusted",
    b"CGPreflightPostEventAccess",
    b"CGRequestPostEventAccess",
    b"CGPreflightListenEventAccess",
    b"CGRequestListenEventAccess",
    b"CGGetEventTapList",
    b"CGAssociateMouseAndMouseCursorPosition",
    b"RegisterEventHotKey",
    b"addGlobalMonitorForEvents",
    b"KeyboardCleanCompanion",
]

ALLOWED_BASE_ENTITLEMENTS = {
    "com.apple.security.app-sandbox",
}
ALLOWED_DISTRIBUTION_ENTITLEMENTS = ALLOWED_BASE_ENTITLEMENTS | {
    "com.apple.application-identifier",
    "application-identifier",
    "com.apple.developer.team-identifier",
}

EXPECTED_PRIVACY_REASONS = {
    "NSPrivacyAccessedAPICategoryUserDefaults": {"CA92.1"},
    "NSPrivacyAccessedAPICategorySystemBootTime": {"35F9.1"},
}

MACHO_MAGICS = {
    b"\xfe\xed\xfa\xce",
    b"\xce\xfa\xed\xfe",
    b"\xfe\xed\xfa\xcf",
    b"\xcf\xfa\xed\xfe",
    b"\xca\xfe\xba\xbe",
    b"\xbe\xba\xfe\xca",
    b"\xca\xfe\xba\xbf",
    b"\xbf\xba\xfe\xca",
}


def require(condition: bool, message: str):
    if not condition:
        raise SystemExit(f"VERIFY FAILED: {message}")


def run_output(cmd):
    return subprocess.check_output(cmd, text=True)


def extract_entitlements(path: Path, arch: str):
    raw = subprocess.check_output(
        ["codesign", "-d", f"--arch={arch}", "--entitlements", "-", "--xml", str(path)],
        stderr=subprocess.DEVNULL,
    )
    return plistlib.loads(raw)


def verify_slice_build_version(binary: Path, arch: str):
    out = run_output(["otool", "-arch", arch, "-l", str(binary)])
    blocks = re.findall(
        r"cmd LC_BUILD_VERSION\b(.*?)(?=\nLoad command |\Z)",
        out,
        flags=re.DOTALL,
    )
    require(len(blocks) >= 1, f"Missing LC_BUILD_VERSION in {arch} slice")
    for block in blocks:
        platform_match = re.search(r"\bplatform\s+(\S+)", block)
        minos_match = re.search(r"\bminos\s+([0-9]+(?:\.[0-9]+)*)", block)
        require(
            platform_match is not None and platform_match.group(1) in ("1", "MACOS"),
            f"Unexpected Mach-O platform in {arch} slice: {block}",
        )
        require(
            minos_match is not None and minos_match.group(1) == EXPECTED_MIN_OS,
            f"Mach-O {arch} minOS mismatch: expected {EXPECTED_MIN_OS}, got {minos_match.group(1) if minos_match else None}",
        )


def find_macho_files(app: Path):
    found = []
    for file_path in sorted(app.rglob("*")):
        if not file_path.is_file() or file_path.is_symlink():
            continue
        with file_path.open("rb") as fh:
            magic = fh.read(4)
        if magic in MACHO_MAGICS:
            found.append(str(file_path.relative_to(app)))
    return found


def scan_bundle_for_forbidden_tokens(app: Path):
    hits = []
    for file_path in sorted(app.rglob("*")):
        if not file_path.is_file() or file_path.is_symlink():
            continue
        data = file_path.read_bytes()
        for token in FORBIDDEN_TOKENS:
            if token in data:
                hits.append((str(file_path.relative_to(app)), token.decode("utf-8")))
    return hits


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--universal",
        action="store_true",
        help="Require both arm64 and x86_64 architectures",
    )
    parser.add_argument(
        "--distribution",
        action="store_true",
        help="Require App Store Distribution cert, provisioning profile, Universal binary, and Hardened Runtime",
    )
    parser.add_argument("app", type=Path)
    args = parser.parse_args()

    app = args.app.resolve()
    require(app.is_dir(), f"App bundle not found: {app}")

    info_path = app / "Contents/Info.plist"
    require(info_path.is_file(), f"Missing Info.plist: {info_path}")
    info = plistlib.loads(info_path.read_bytes())

    exec_name = info.get("CFBundleExecutable")
    require(exec_name == "KeyboardCleanScreenCare", f"Unexpected CFBundleExecutable: {exec_name}")
    binary = app / "Contents/MacOS" / exec_name
    require(binary.is_file(), f"Main executable not found: {binary}")

    # 1. Strict deep code signature check across bundle
    subprocess.run(["codesign", "--verify", "--deep", "--strict", str(app)], check=True)

    # 2. Mach-O executable inventory (must contain ONLY the single main executable)
    macho_files = find_macho_files(app)
    expected_rel_exec = f"Contents/MacOS/{exec_name}"
    require(
        macho_files == [expected_rel_exec],
        f"Unexpected Mach-O binaries in MAS bundle: expected [{expected_rel_exec}], found {macho_files}",
    )

    # 3. Metadata checks
    require(info.get("CFBundleIdentifier") == EXPECTED_BUNDLE_ID, f"Bundle ID mismatch: {info.get('CFBundleIdentifier')}")
    require(info.get("LSMinimumSystemVersion") == EXPECTED_MIN_OS, f"LSMinimumSystemVersion mismatch: {info.get('LSMinimumSystemVersion')}")
    require(info.get("ITSAppUsesNonExemptEncryption") is False, "ITSAppUsesNonExemptEncryption must be false")
    require(info.get("LSApplicationCategoryType") == "public.app-category.utilities", "Wrong LSApplicationCategoryType")

    # 4. Architecture & per-slice Mach-O minOS + entitlements checks
    archs = sorted(run_output(["lipo", "-archs", str(binary)]).split())
    require(len(archs) >= 1, "No architectures found in main executable")
    if args.universal or args.distribution:
        require(archs == ["arm64", "x86_64"], f"Expected Universal [arm64, x86_64], got {archs}")

    allowed_keys = ALLOWED_DISTRIBUTION_ENTITLEMENTS if args.distribution else ALLOWED_BASE_ENTITLEMENTS
    per_arch_entitlements = {}
    for arch in archs:
        verify_slice_build_version(binary, arch)
        ent = extract_entitlements(app, arch)
        require(ent.get("com.apple.security.app-sandbox") is True, f"app-sandbox missing on {arch}: {ent}")
        unexpected = set(ent.keys()) - allowed_keys
        require(not unexpected, f"Unexpected entitlements on {arch}: {sorted(unexpected)}")
        for key in ent:
            require("temporary-exception" not in key, f"Forbidden temporary exception on {arch}: {key}")
            require("get-task-allow" not in key, f"Forbidden debug entitlement on {arch}: {key}")
        per_arch_entitlements[arch] = ent

        linked = run_output(["otool", "-arch", arch, "-L", str(binary)])
        require("/System/Library/PrivateFrameworks/" not in linked, f"PrivateFramework linked in {arch}:\n{linked}")

    # 5. Privacy manifest check (including exact reason codes)
    privacy_path = app / "Contents/Resources/PrivacyInfo.xcprivacy"
    require(privacy_path.is_file(), "Missing PrivacyInfo.xcprivacy")
    privacy = plistlib.loads(privacy_path.read_bytes())
    require(privacy.get("NSPrivacyTracking") is False, f"NSPrivacyTracking must be false: {privacy}")
    require(privacy.get("NSPrivacyCollectedDataTypes") == [], f"NSPrivacyCollectedDataTypes must be empty: {privacy}")
    api_types = privacy.get("NSPrivacyAccessedAPITypes")
    require(isinstance(api_types, list) and len(api_types) > 0, f"Invalid NSPrivacyAccessedAPITypes: {privacy}")
    observed_reasons = {}
    for entry in api_types:
        cat = entry.get("NSPrivacyAccessedAPIType")
        reasons = set(entry.get("NSPrivacyAccessedAPITypeReasons", []))
        require(bool(cat) and bool(reasons), f"Invalid privacy API entry: {entry}")
        require(cat not in observed_reasons, f"Duplicate privacy API category in manifest: {cat}")
        observed_reasons[cat] = reasons
    require(
        observed_reasons == EXPECTED_PRIVACY_REASONS,
        f"Privacy API reasons mismatch: expected {EXPECTED_PRIVACY_REASONS}, got {observed_reasons}",
    )

    # 6. Forbidden private API / global-hook string scan across entire bundle
    hits = scan_bundle_for_forbidden_tokens(app)
    require(not hits, f"Forbidden MAS tokens detected in bundle: {hits}")

    # 7. Per-architecture distribution checks (provisioning profile, Apple Distribution cert, team)
    if args.distribution:
        profile_path = app / "Contents/embedded.provisionprofile"
        require(profile_path.is_file(), "Missing Contents/embedded.provisionprofile")
        profile = plistlib.loads(
            subprocess.check_output(
                ["security", "cms", "-D", "-i", str(profile_path)],
                stderr=subprocess.DEVNULL,
            )
        )
        now_utc = datetime.datetime.now(datetime.timezone.utc).replace(tzinfo=None)
        require(profile["ExpirationDate"] > now_utc, "Provisioning profile is expired")
        require(
            not profile.get("ProvisionsAllDevices") and not profile.get("ProvisionedDevices"),
            "Distribution provisioning profile must not be a development/ad-hoc profile",
        )
        profile_ent = profile["Entitlements"]
        require(
            not profile_ent.get("get-task-allow") and not profile_ent.get("com.apple.security.get-task-allow"),
            "Provisioning profile must not allow get-task-allow",
        )
        require(EXPECTED_TEAM in profile["TeamIdentifier"], f"Wrong team in profile: {profile['TeamIdentifier']}")

        expected_app_id = f"{EXPECTED_TEAM}.{EXPECTED_BUNDLE_ID}"
        profile_cert_hashes = {hashlib.sha256(c).digest() for c in profile["DeveloperCertificates"]}

        for arch in archs:
            ent = per_arch_entitlements[arch]
            require(
                ent.get("com.apple.developer.team-identifier") == EXPECTED_TEAM,
                f"Wrong team entitlement on {arch}: {ent}",
            )
            app_id_keys = [
                k for k in ("com.apple.application-identifier", "application-identifier") if k in ent
            ]
            require(
                len(app_id_keys) == 1 and ent[app_id_keys[0]] == profile_ent.get(app_id_keys[0]) == expected_app_id,
                f"App identifier mismatch or conflicting keys on {arch}: keys={app_id_keys} entitlements={ent} profile={profile_ent}",
            )

            desc = subprocess.check_output(
                ["codesign", "-dvv", f"--arch={arch}", str(app)],
                stderr=subprocess.STDOUT,
                text=True,
            )
            require(f"TeamIdentifier={EXPECTED_TEAM}" in desc, f"Missing TeamIdentifier on {arch}:\n{desc}")
            require("(runtime)" in desc, f"Hardened runtime missing on {arch}:\n{desc}")
            require("Timestamp=" in desc, f"Secure timestamp missing on {arch}:\n{desc}")
            require(
                "Authority=Apple Distribution:" in desc
                or "Authority=3rd Party Mac Developer Application:" in desc,
                f"Not signed with App Store distribution identity on {arch}:\n{desc}",
            )

            with tempfile.TemporaryDirectory() as tmp:
                prefix = str(Path(tmp) / f"cert-{arch}-")
                subprocess.run(
                    ["codesign", "-d", f"--arch={arch}", f"--extract-certificates={prefix}", str(app)],
                    check=True,
                    capture_output=True,
                )
                leaf = Path(prefix + "0").read_bytes()
                require(
                    hashlib.sha256(leaf).digest() in profile_cert_hashes,
                    f"Leaf signing certificate on {arch} is not authorized by embedded.provisionprofile",
                )

    summary = {
        "bundleIdentifier": info["CFBundleIdentifier"],
        "version": info["CFBundleShortVersionString"],
        "build": info["CFBundleVersion"],
        "architectures": archs,
        "machoExecutables": macho_files,
        "minosPerArch": {arch: EXPECTED_MIN_OS for arch in archs},
        "entitlementsPerArch": {arch: sorted(ent.keys()) for arch, ent in per_arch_entitlements.items()},
        "hasAssetsCar": (app / "Contents/Resources/Assets.car").is_file(),
        "hasIcns": (app / "Contents/Resources/AppIcon.icns").is_file(),
        "forbiddenTokens": 0,
        "distributionChecks": args.distribution,
        "status": "PASSED",
    }
    print(json.dumps(summary, indent=2))


if __name__ == "__main__":
    main()
