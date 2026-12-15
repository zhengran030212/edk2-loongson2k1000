"""Stage the pinned graphical setup package and its native staged-save browser."""

import argparse
import importlib.util
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

# These are the complete native browser sources used by ModernSetupPkg's
# reference SDK b03a21a6 and the board's SDK 73bff006.
BROWSER_TREE = "9c5aa1787bdddeb6df17c0747d0d63cfbc9d3bd9"
BROWSER = Path("MdeModulePkg/Universal/SetupBrowserDxe")


def prepare(port, edk):
    upstream = port / "ModernSetupPkg"
    target = edk / "ModernSetupPkg"
    for directory in ("Application", "Include", "Library", "Universal"):
        shutil.copytree(upstream / directory, target / directory, dirs_exist_ok=True)
    for name in ("ModernSetupPkg.dec", "LICENSE", "THIRD_PARTY_NOTICES.md"):
        shutil.copy2(upstream / name, target / name)

    # Keep the vendor checkout pristine. The pinned Loongson GCC ships its
    # freestanding headers without a target libc, unlike the upstream CI SDK.
    spike = edk / "LvglSpikePkg"
    source = upstream / "Experimental/LvglSpikePkg"
    if spike.is_symlink():
        if spike.resolve() != source.resolve():
            raise ValueError(f"unexpected LvglSpikePkg in {edk}")
        spike.unlink()
    shutil.copytree(source, spike, dirs_exist_ok=True, ignore=shutil.ignore_patterns("lvgl"))
    core = spike / "Library/LvglLib"
    pinned = upstream / "External/lvgl"
    link = core / "lvgl"
    if not link.exists():
        link.symlink_to(pinned, target_is_directory=True)
    if link.resolve() != pinned.resolve():
        raise ValueError(f"unexpected LVGL source in {core}")
    # This upstream tree only needs the printf format macros from inttypes.h.
    # GCC's freestanding stdint.h uses long for 64-bit integers on LP64.
    formats = (port / "LvglPkg/Library/LvglLib/inttypes.h").read_text()
    (core / "inttypes.h").write_text(formats.replace('"ll', '"l'))
    for inf in (core / "LvglCoreLib.inf", target / "Library/ModernUiLvglRendererLib/ModernUiRendererLib.inf"):
        inf.write_text(inf.read_text().replace("-DLV_CONF_INCLUDE_SIMPLE", "-ffreestanding -U__linux__ -DLV_CONF_INCLUDE_SIMPLE"))

    subprocess.run(
        ["patch", "--batch", "-s", "-p1", "-i", port / "assets/setup/education-pi.patch"],
        cwd=target, check=True,
    )
    subprocess.run(
        ["patch", "--batch", "-s", "-p1", "-i", port / "assets/setup/usb-ui.patch"],
        cwd=target, check=True,
    )
    subprocess.run(
        ["patch", "--batch", "-s", "-p1", "-i", port / "assets/setup/education-la.patch"],
        cwd=target, check=True,
    )
    app = target / "Application/ModernSetupApp"
    art = port / "assets/setup/loong"
    for filename in ("LoongsonUi.h", "LoongsonUi.c", "LoongsonGlue.c"):
        shutil.copyfile(art / filename, app / filename)
    # Extend the upstream subset with the translated native HII and board
    # pages. Several stock EDK II UNI sources use UTF-16 with a BOM.
    font = os.environ.get("SETUP_CJK_FONT", "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc")
    board = port / "Platform/Loongson/Loongson2K1000Pkg/LoongsonOverclockDxe"
    with tempfile.TemporaryDirectory() as temporary:
        command = [
            sys.executable, upstream / "Scripts/generate-font-glyphs.py",
            "--font", font, "--font-index", "2", "--preserve-existing",
            "--output", target / "Library/ModernUiRendererLib/ModernUiGlyphs.c",
        ]
        for source in sorted((target / "Application/ModernSetupApp").glob("*.c")):
            command.extend(["--source", source])
        command.extend(["--source", target / "Library/ModernUiCustomizedDisplayLib/CustomizedDisplayLibInternal.c"])
        command.extend(["--source", target / "Library/ModernUiStringLib/ModernUiStringLib.c"])
        uni_sources = sorted((port / "assets/hii-zh").rglob("*.uni"))
        uni_sources += [board / "OverclockStrings.uni", target / "Library/ModernUiCustomizedDisplayLib/CustomizedDisplayLib.uni"]
        uni_sources.append(target / "Universal/ModernDisplayEngineDxe/FormDisplayStr.uni")
        for source in uni_sources:
            raw = source.read_bytes()
            encoding = "utf-16" if raw.startswith((b"\xff\xfe", b"\xfe\xff")) else "utf-8-sig"
            normalized = Path(temporary) / source.name
            normalized.write_text(raw.decode(encoding), encoding="utf-8")
            command.extend(["--source", normalized])
        subprocess.run(command, cwd=upstream, check=True)

    engine = target / "Library/ModernUiEngineLib"
    # Keep the RGB565 background within the 4 MiB SPI budget. Apply the
    # smaller limit only in the build overlay of this pinned generator.
    generator = (upstream / "Scripts/generate-home-background.py").read_text()
    if generator.count("image.thumbnail((1280, 800)") != 1:
        raise ValueError("unexpected background generator revision")
    with tempfile.TemporaryDirectory() as temporary:
        bounded = Path(temporary) / "encode565.py"
        bounded.write_text(generator.replace("image.thumbnail((1280, 800)", "image.thumbnail((1200, 462)"))
        subprocess.run([
            sys.executable, bounded, art / "edu-dragon.png",
            app / "ModernSetupHomeBackground.generated.h",
        ], check=True)

    # Use the same type family in the navigation, hero and dynamic rows.
    heavy = os.environ.get("SETUP_CJK_BOLD", str(Path(font).with_name("NotoSansCJK-Bold.ttc")))
    subprocess.run([sys.executable, port / "tools/loong_font.py", app, font, heavy, "2"], check=True)
    # The mark is composited independently of any system status fields.
    from PIL import Image
    mark = target / "Application/ModernSetupApp/LoongsonMark.generated.h"
    with Image.open(port / "assets/setup/loongson.png") as original:
        if original.size != (226, 60) or original.mode != "RGBA":
            raise ValueError("unexpected Loongson wordmark format")
        data = original.tobytes()
        lines = [f"#define MARK_WIDTH {original.width}", f"#define MARK_HEIGHT {original.height}",
                 "STATIC CONST UINT8 mLoongsonMark[] = {"]
        lines.extend("  " + ", ".join(str(x) for x in data[i:i+24]) + "," for i in range(0, len(data), 24))
        mark.write_text("\n".join(lines + ["};", ""]))
    # The photograph belongs to the application only. Native HII forms
    # keep their own flat surface and never load another copy of the art.

    # Keep the browser bound to the exact native source the upstream review
    # implementation was written for, including the working-copy input bytes.
    tree = subprocess.check_output(
        ["git", "-C", edk, "rev-parse", f"HEAD:{BROWSER}"], text=True
    ).strip()
    if tree != BROWSER_TREE:
        raise ValueError(f"unsupported native setup browser tree {tree}")
    clean = {}
    records = subprocess.check_output(["git", "-C", edk, "ls-tree", tree], text=True)
    for record in records.splitlines():
        metadata, name = record.split("\t")
        contents = (edk / BROWSER / name).read_bytes()
        expected = subprocess.check_output(["git", "-C", edk, "cat-file", "blob", metadata.split()[2]])
        if contents != expected:
            raise ValueError(f"native browser input differs: {name}")
        clean[Path(name)] = contents

    spec = importlib.util.spec_from_file_location("save_review", upstream / "Scripts/SaveReview/runtime_overlay.py")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    review = target / "SetupBrowserReview"
    review.mkdir(exist_ok=True)
    for name, contents in module.apply(clean, upstream).items():
        (review / name).write_bytes(contents)

    # Stamp the staged module, leaving the pinned upstream checkout pristine.
    generator = target / "Scripts/generate-build-stamp.py"
    generator.parent.mkdir(exist_ok=True)
    shutil.copy2(upstream / "Scripts" / generator.name, generator)
    env = os.environ.copy()
    env.setdefault("SOURCE_DATE_EPOCH", subprocess.check_output(
        ["git", "-C", port, "show", "-s", "--format=%ct", "HEAD"], text=True
    ).strip())
    subprocess.run([sys.executable, generator], env=env, check=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("edk", type=Path)
    prepare(Path(__file__).resolve().parents[1], parser.parse_args().edk.resolve())
