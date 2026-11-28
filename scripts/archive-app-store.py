#!/usr/bin/env python3
"""Create a clean .xcarchive with UUID-verified dSYMs for KeyboardClean Screen Care.app.

Stages inside a temporary directory and atomically moves into the destination only
after dSYM UUID verification and strict codesign validation succeed.
"""
import argparse
import datetime
import os
import plistlib
import re
import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent


def require(cond: bool, msg: str):
    if not cond:
        raise SystemExit(f"ARCHIVE FAILED: {msg}")


def slice_uuids(path: Path):
    lines = subprocess.check_output(["dwarfdump", "--uuid", str(path)], text=True).splitlines()
    return sorted((line.split()[1], line.split()[2]) for line in lines if line.startswith("UUID:"))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--app",
        type=Path,
        default=ROOT / "dist/app-store/KeyboardClean Screen Care.app",
    )
    parser.add_argument("--output", type=Path)
    parser.add_argument(
        "--organizer",
        action="store_true",
        help="Copy the new archive into ~/Library/Developer/Xcode/Archives for Xcode Organizer",
    )
    args = parser.parse_args()

    app = args.app.resolve()
    subprocess.run(
        ["python3", str(ROOT / "scripts/verify-app-store.py"), "--distribution", str(app)],
        check=True,
    )
    info = plistlib.loads((app / "Contents/Info.plist").read_bytes())
    version, build = info["CFBundleShortVersionString"], info["CFBundleVersion"]
    require(bool(re.fullmatch(r"[0-9]+(?:\.[0-9]+)*", version)) and build.isdigit(), "Invalid version/build")

    archive = (
        args.output
        or ROOT / f".build/app-store-signing/KeyboardCleanScreenCare-{version}-{build}.xcarchive"
    ).resolve()
    if archive.exists():
        parser.error(f"Archive already exists: {archive}")

    sig = subprocess.run(
        ["codesign", "-dv", "--verbose=2", str(app)],
        capture_output=True,
        text=True,
        check=True,
    ).stderr
    identity = next(line.removeprefix("Authority=") for line in sig.splitlines() if line.startswith("Authority="))
    team = next(line.removeprefix("TeamIdentifier=") for line in sig.splitlines() if line.startswith("TeamIdentifier="))

    binary = app / "Contents/MacOS/KeyboardCleanScreenCare"
    archs = sorted(subprocess.check_output(["lipo", "-archs", str(binary)], text=True).split())
    require(archs == ["arm64", "x86_64"], f"Expected Universal binary, got {archs}")

    now = datetime.datetime.now(datetime.timezone.utc)
    organizer = (
        Path.home()
        / "Library/Developer/Xcode/Archives"
        / now.astimezone().strftime("%Y-%m-%d")
        / archive.name
    )
    if args.organizer and organizer.exists():
        parser.error(f"Organizer archive already exists: {organizer}")

    archive.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=archive.parent, prefix=".archive-stage-") as tmp:
        staged = Path(tmp) / archive.name
        (staged / "Products/Applications").mkdir(parents=True)
        subprocess.run(
            ["ditto", str(app), str(staged / "Products/Applications/KeyboardClean Screen Care.app")],
            check=True,
        )

        metadata = {
            "ApplicationProperties": {
                "ApplicationPath": "Applications/KeyboardClean Screen Care.app",
                "Architectures": archs,
                "CFBundleIdentifier": info["CFBundleIdentifier"],
                "CFBundleShortVersionString": version,
                "CFBundleVersion": build,
                "SigningIdentity": identity,
                "Team": team,
            },
            "ArchiveVersion": 2,
            "CreationDate": now.replace(tzinfo=None),
            "Name": "KeyboardClean Screen Care",
            "SchemeName": "KeyboardCleanScreenCare",
        }
        (staged / "Info.plist").write_bytes(plistlib.dumps(metadata))

        symbols = staged / "dSYMs/KeyboardCleanScreenCare.app.dSYM"
        symbols.parent.mkdir(exist_ok=True)
        subprocess.run(["dsymutil", str(binary), "-o", str(symbols)], check=True)
        bin_uuids = slice_uuids(binary)
        sym_uuids = slice_uuids(symbols)
        require(bool(bin_uuids) and bin_uuids == sym_uuids, f"dSYM UUID mismatch: {bin_uuids} vs {sym_uuids}")

        subprocess.run(
            ["codesign", "--verify", "--deep", "--strict", str(staged / "Products/Applications/KeyboardClean Screen Care.app")],
            check=True,
        )

        require(not archive.exists(), f"Archive destination appeared concurrently: {archive}")
        os.rename(staged, archive)

    if args.organizer:
        organizer.parent.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=organizer.parent, prefix=".organizer-stage-") as org_tmp:
            org_staged = Path(org_tmp) / organizer.name
            subprocess.run(["ditto", str(archive), str(org_staged)], check=True)
            require(not organizer.exists(), f"Organizer destination appeared concurrently: {organizer}")
            os.rename(org_staged, organizer)
        print(organizer)
    else:
        print(archive)


if __name__ == "__main__":
    main()
