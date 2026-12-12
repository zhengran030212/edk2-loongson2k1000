#!/usr/bin/env python3
"""Inspect the Chinese default theme shot by test-monitor-modes.py --setup-media."""

import argparse
import hashlib
import json
import re
from pathlib import Path

from PIL import Image, ImageChops


def ink(image):
    # Both gold and neutral text have a bright green channel. Ignore unlit
    # surfaces, row selection backgrounds and thin separators.
    return image.getchannel("G").point(lambda v: 255 if v > 110 else 0)


def lines(name, mask, count):
    projection = bytes(mask.getprojection()[1])
    # A single blank scanline can occur within a glyph.
    runs = list(re.finditer(rb"\x01+(?:\x00\x01+)*", projection))
    if len(runs) != count or any(not 8 <= len(r[0]) <= 19 for r in runs):
        raise ValueError(
            f"{name}: expected {count} distinct lines, got {[r.span() for r in runs]}"
        )


def check_popup(name, image, count):
    w, h = image.size
    body = ink(image.crop((45, h * 3 // 10, w - 45, h * 27 // 40)))
    box = body.getbbox()
    if not box or box[0] < body.width // 2 - 160 or box[2] > body.width // 2 + 160:
        raise ValueError(f"{name}: empty popup or underlying text on either side")
    lines(name, body, count)


def check_boot(name, image):
    w, h = image.size
    left = 24 + (200 if w >= 920 else 0)
    height, stride = (48, 54) if h == 480 else (52, 60)
    # Three boot entries and the maintenance row. Check each visible gap
    # between the two-line label and its single-line, right-aligned state.
    for i in range(4):
        y = 130 + 64 + i * stride
        row = ink(image.crop((left + 24, y, w - 54, y + height)))
        columns = bytes(row.getprojection()[0]).rstrip(b"\x00")
        gaps = list(re.finditer(rb"\x00{14,}", columns))
        if not gaps or gaps[-1].start() < 110 or len(columns) < row.width - 35:
            raise ValueError(f"{name} row {i + 1}: missing label/state separation")
        x1, x2 = gaps[-1].span()
        lines(f"{name} row {i + 1} label", row.crop((0, 0, x1, height)), 2)
        lines(f"{name} row {i + 1} state", row.crop((x2, 0, row.width, height)), 1)


def checkbox_mask(image):
    return ImageChops.subtract(image.getchannel("B"), image.getchannel("R")).point(
        lambda v: 255 if v > 100 else 0
    )


def check(folder, firmware):
    info = json.loads((folder / "readback.json").read_text())
    w, h = info["size"]
    if firmware and firmware != info["firmware_sha256"]:
        raise ValueError(f"{folder}: wrong firmware")
    pages = info["pages"]
    if len(pages) != 29 or len(set(pages.values())) != len(pages):
        raise ValueError(f"{folder}: incomplete or duplicate setup pages")
    if info["pitch"] != (w * 4 + 255) // 256 * 256:
        raise ValueError(f"{folder}: unexpected DC stride")

    def read(name):
        with Image.open(folder / f"{name}.png") as src:
            return src.convert("RGB")

    for name, expected in pages.items():
        image = read(name)
        digest = hashlib.sha256(image.crop((0, 48, w, h - 36)).tobytes()).hexdigest()
        if image.size != (w, h) or digest != expected:
            raise ValueError(f"{folder}/{name}: surface differs from capture")
    check_popup("clock-options", read("clock-options"), 5)
    check_popup("save-prompt", read("save-prompt"), 2)
    for name in ("boot", "boot-next"):
        check_boot(name, read(name))

    # The one-change review clears the full screen. Tab may move the
    # highlight between the last two buttons, without touching the text.
    review, confirm = read("save-review"), read("save-confirm")
    half = min(w - 48, 864) // 2
    top = (h - 328) // 2
    expected = (w // 2 - half, top, w // 2 + half, top + 328)
    for frame in (review, confirm):
        if frame.getbbox() != expected:
            raise ValueError("review: underlying form visible or panel clipped")
        lines("review", ink(frame.crop((0, top, w, top + 228))), 6)
    diff = ImageChops.difference(review, confirm).getbbox()
    if not diff or diff[0] < w // 2 or (diff[1], diff[3]) != (top + 236, top + 280):
        raise ValueError("review: unexpected Tab highlight or background change")

    # A preference popup must either cover an entire checkbox or leave it
    # intact. The 480-line theme menu covers all three.
    base = checkbox_mask(read("preferences"))
    if base.getbbox() is None:
        raise ValueError("preferences: missing checkboxes")
    for name in ("theme", "profile-edit"):
        mask = checkbox_mask(read(name))
        if (h == 480 and name == "theme") or (h > 480 and name == "profile-edit"):
            if mask.getbbox():
                raise ValueError(f"{name}: blue checkbox visible under popup")
        for run in re.finditer(rb"\x01+", bytes(base.getprojection()[1])):
            box = (0, run.start(), w, run.end())
            part = mask.crop(box)
            if part.getbbox() and ImageChops.difference(part, base.crop(box)).getbbox():
                raise ValueError(f"{name}: partial checkbox at y={run.start()}")

    if h == 480:
        for name, count in (("system", 11), ("performance", 12), ("diagnostics", 10)):
            lines(name, ink(read(name).crop((42, 140, 219, 414))), count)
    print(
        f"PASS {folder.name} {w}x{h} pitch={info['pitch']}: {len(pages)} surfaces, "
        "popups, boot labels and states, review, checkboxes"
        + (", compact summaries" if h == 480 else "")
    )


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--firmware", type=Path)
    parser.add_argument("folders", type=Path, nargs="+")
    args = parser.parse_args()
    digest = (
        hashlib.sha256(args.firmware.read_bytes()).hexdigest()
        if args.firmware
        else None
    )
    for folder in args.folders:
        check(folder, digest)
