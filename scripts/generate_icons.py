#!/usr/bin/env python3
"""Render KeyboardClean SVG icon masters into macOS .icns, Windows .ico, and PNG assets."""

from __future__ import annotations

import io
import os
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path
from PIL import Image


ROOT = Path(__file__).resolve().parent.parent
ICON_DIR = ROOT / "assets" / "icon"
WINDOWS_DIR = ROOT / "windows"


def find_browser() -> Path:
    candidates = [
        Path(os.environ.get("PROGRAMFILES", "")) / "Google/Chrome/Application/chrome.exe",
        Path(os.environ.get("PROGRAMFILES(X86)", "")) / "Microsoft/Edge/Application/msedge.exe",
        Path(os.environ.get("PROGRAMFILES", "")) / "Microsoft/Edge/Application/msedge.exe",
        Path(os.environ.get("LOCALAPPDATA", "")) / "Google/Chrome/Application/chrome.exe",
        Path("/Applications/Google Chrome.app/Contents/MacOS/Google Chrome"),
        Path("/Applications/Microsoft Edge.app/Contents/MacOS/Microsoft Edge"),
    ]
    for cmd in ("google-chrome", "chromium", "msedge"):
        resolved = shutil.which(cmd)
        if resolved:
            candidates.append(Path(resolved))
    for candidate in candidates:
        if candidate and candidate.is_file():
            return candidate
    raise RuntimeError("No Chromium/Edge/Chrome browser found for SVG rasterization.")


def rasterize_svg(browser: Path, svg_path: Path, size: int = 1024) -> Image.Image:
    svg_markup = svg_path.read_text(encoding="utf-8")
    with tempfile.TemporaryDirectory(prefix="kbclean-icon-") as tmp:
        tmp_dir = Path(tmp)
        html_path = tmp_dir / "render.html"
        out_png = tmp_dir / "out.png"
        html_path.write_text(
            f"""<!DOCTYPE html>
<html>
<head><meta charset="utf-8"><style>
html, body {{ margin: 0; padding: 0; width: {size}px; height: {size}px; overflow: hidden; background: transparent; }}
svg {{ display: block; width: {size}px; height: {size}px; }}
</style></head>
<body>{svg_markup}</body>
</html>""",
            encoding="utf-8",
        )
        cmd = [
            str(browser),
            "--headless=new",
            "--disable-gpu",
            "--hide-scrollbars",
            "--force-device-scale-factor=1",
            "--default-background-color=00000000",
            f"--window-size={size},{size}",
            f"--screenshot={out_png}",
            html_path.as_uri(),
        ]
        result = subprocess.run(cmd, capture_output=True, text=True)
        if result.returncode != 0 or not out_png.is_file():
            raise RuntimeError(
                f"Failed to rasterize {svg_path.name} (code {result.returncode}): {result.stderr}"
            )
        img = Image.open(out_png).convert("RGBA")
        if img.size != (size, size):
            img = img.crop((0, 0, size, size))
        for cx, cy in ((0, 0), (size - 1, 0), (0, size - 1), (size - 1, size - 1)):
            if img.getpixel((cx, cy))[3] != 0:
                raise RuntimeError(
                    f"Corner ({cx},{cy}) of {svg_path.name} is opaque ({img.getpixel((cx, cy))}); expected transparent alpha."
                )
        return img.copy()


def resize_rgba(img: Image.Image, size: int) -> Image.Image:
    if img.size == (size, size):
        return img
    return img.resize((size, size), Image.Resampling.LANCZOS)


def to_png_bytes(img: Image.Image) -> bytes:
    buf = io.BytesIO()
    img.save(buf, format="PNG", optimize=True)
    return buf.getvalue()


def to_ico_dib_bytes(img: Image.Image) -> bytes:
    """Encode an RGBA image as a 32-bit BGRA ICO DIB (BITMAPINFOHEADER + XOR + AND mask)."""
    w, h = img.size
    rgba = img.convert("RGBA")
    pixels = rgba.tobytes()

    xor_rows = bytearray()
    row_stride = w * 4
    for y in range(h - 1, -1, -1):
        row = pixels[y * row_stride : (y + 1) * row_stride]
        for i in range(0, row_stride, 4):
            r, g, b, a = row[i], row[i + 1], row[i + 2], row[i + 3]
            xor_rows.extend((b, g, r, a))

    and_row_bytes = ((w + 31) // 32) * 4
    and_mask = bytearray()
    for y in range(h - 1, -1, -1):
        row_bits = bytearray(and_row_bytes)
        for x in range(w):
            alpha = pixels[(y * w + x) * 4 + 3]
            if alpha == 0:
                row_bits[x // 8] |= 0x80 >> (x % 8)
        and_mask.extend(row_bits)

    header = struct.pack(
        "<IIIHHIIIIII",
        40,
        w,
        h * 2,
        1,
        32,
        0,
        len(xor_rows) + len(and_mask),
        0, 0, 0, 0,
    )
    return header + bytes(xor_rows) + bytes(and_mask)


def write_ico(path: Path, frames: list[tuple[int, Image.Image]]) -> None:
    """Write a Windows .ico with 32-bit DIBs for <=128px and PNG for 256px."""
    entries: list[tuple[int, bytes]] = []
    for size, img in frames:
        resized = resize_rgba(img, size)
        payload = to_png_bytes(resized) if size >= 256 else to_ico_dib_bytes(resized)
        entries.append((size, payload))

    count = len(entries)
    out = bytearray(struct.pack("<HHH", 0, 1, count))
    offset = 6 + count * 16
    for size, payload in entries:
        dim = 0 if size >= 256 else size
        out.extend(struct.pack("<BBBBHHII", dim, dim, 0, 0, 1, 32, len(payload), offset))
        offset += len(payload)
    for _, payload in entries:
        out.extend(payload)
    path.write_bytes(bytes(out))


def write_icns(path: Path, mac_master: Image.Image) -> None:
    """Write a macOS .icns container with all standard & Retina PNG chunks (16px to 1024px)."""
    spec: list[tuple[bytes, int]] = [
        (b"icp4", 16),
        (b"ic11", 32),
        (b"icp5", 32),
        (b"ic12", 64),
        (b"ic07", 128),
        (b"ic13", 256),
        (b"ic08", 256),
        (b"ic14", 512),
        (b"ic09", 512),
        (b"ic10", 1024),
    ]
    png_cache: dict[int, bytes] = {}
    chunks = bytearray()
    for ostype, size in spec:
        if size not in png_cache:
            png_cache[size] = to_png_bytes(resize_rgba(mac_master, size))
        payload = png_cache[size]
        chunks.extend(ostype)
        chunks.extend(struct.pack(">I", 8 + len(payload)))
        chunks.extend(payload)

    total_len = 8 + len(chunks)
    path.write_bytes(b"icns" + struct.pack(">I", total_len) + bytes(chunks))


def main() -> int:
    browser = find_browser()
    print(f"Using browser: {browser}")

    mac_idle = rasterize_svg(browser, ICON_DIR / "macos-app-icon.svg", 1024)
    mac_locked = rasterize_svg(browser, ICON_DIR / "macos-locked-icon.svg", 1024)
    win_idle = rasterize_svg(browser, ICON_DIR / "windows-app-icon.svg", 1024)
    win_locked = rasterize_svg(browser, ICON_DIR / "windows-locked-icon.svg", 1024)
    tray_idle = rasterize_svg(browser, ICON_DIR / "windows-tray-idle.svg", 1024)
    tray_locked = rasterize_svg(browser, ICON_DIR / "windows-tray-locked.svg", 1024)

    # Master 1024x1024 PNG previews (idle + locked)
    for out_name, image in (("AppIcon.png", mac_idle), ("AppIconLocked.png", mac_locked)):
        p = ICON_DIR / out_name
        image.save(p, format="PNG", optimize=True)
        print(f"Wrote {p} ({p.stat().st_size:,} bytes)")

    # macOS .icns bundles (normal + locked state)
    for out_name, image in (("AppIcon.icns", mac_idle), ("AppIconLocked.icns", mac_locked)):
        p = ICON_DIR / out_name
        write_icns(p, image)
        print(f"Wrote {p} ({p.stat().st_size:,} bytes)")

    # Windows multi-resolution normal app icon (.ico)
    win_app_ico = WINDOWS_DIR / "KeyboardClean.ico"
    write_ico(
        win_app_ico,
        [
            (16, tray_idle),
            (20, tray_idle),
            (24, tray_idle),
            (32, tray_idle),
            (40, win_idle),
            (48, win_idle),
            (64, win_idle),
            (128, win_idle),
            (256, win_idle),
        ],
    )
    print(f"Wrote {win_app_ico} ({win_app_ico.stat().st_size:,} bytes)")

    # Windows multi-resolution locked app & tray icon (.ico) — full sizes so taskbar/window & tray all switch crisply
    win_locked_ico = WINDOWS_DIR / "KeyboardCleanLocked.ico"
    write_ico(
        win_locked_ico,
        [
            (16, tray_locked),
            (20, tray_locked),
            (24, tray_locked),
            (32, tray_locked),
            (40, win_locked),
            (48, win_locked),
            (64, win_locked),
            (128, win_locked),
            (256, win_locked),
        ],
    )
    print(f"Wrote {win_locked_ico} ({win_locked_ico.stat().st_size:,} bytes)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
