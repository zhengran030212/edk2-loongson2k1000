#!/usr/bin/env python3
"""Exercise the actual SEC timeout branches in the LoongsonLab ls2k model."""

import argparse
import re
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "os/distro-test"))
from checkpoint import Debug

FLASH_BASE = 0x900000001C000000


def symbol(disassembly, name):
    match = re.search(
        r"^([a-f0-9]+) <" + re.escape(name) + r">:$", disassembly, re.MULTILINE
    )
    if match is None:
        raise ValueError(f"missing SEC symbol {name}")
    return int(match[1], 16)


def run(args):
    image = args.firmware.read_bytes()
    disassembly = subprocess.check_output([args.objdump, "-d", args.symbols], text=True)
    fixup = 0x2000 - symbol(disassembly, "_ModuleEntryPoint")
    args.output.mkdir(parents=True, exist_ok=False)
    for tag, routine, counter, notice in (
        ("pll", "WaitPllLock", 15, b"PLL lock timeout @ 1fe00480"),
        ("ddr", "WaitDdrInitDone", 2, b"DDR init timeout"),
        ("pix1", "WaitPllLock", 15, b"PLL lock timeout @ 1fe004c0"),
    ):
        block = disassembly.split(f"<{routine}>:\n", 1)[1].split("\n\n", 1)[0]
        match = re.search(
            r"^\s*([a-f0-9]+):\s+([a-f0-9]{8})\s+bnez\s+\$a0,", block, re.MULTILINE
        )
        if match is None:
            raise ValueError(f"missing ready-bit branch in {routine}")
        branch = int(match[1], 16) + fixup
        if int.from_bytes(image[branch : branch + 4], "little") != int(match[2], 16):
            raise ValueError(
                "SEC symbol file differs from the actual flash instruction"
            )
        log = args.output / f"{tag}-uart.log"
        with tempfile.TemporaryDirectory() as temp:
            work = Path(temp)
            (work / "spi").write_bytes(image.ljust(16 << 20, b"\xff"))
            command = [
                args.qemu,
                "-M",
                "ls2k",
                "-smp",
                "2",
                "-m",
                "2G",
                "-net",
                "none",
                "-display",
                "none",
                "-serial",
                f"file:{log}",
                "-drive",
                "if=pflash,format=raw,file=spi",
                "-S",
                "-gdb",
                "unix:debug,server,nowait",
            ]
            qemu = subprocess.Popen(
                command, cwd=work, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL
            )
            try:
                debug = Debug(work / "debug")
                try:
                    debug.packet("qSupported:qXfer:features:read+")
                    debug.packet("qXfer:features:read:target.xml:0,fff")
                    if tag == "pix1":
                        clock = disassembly.split("<ClkSettingAsm>:\n", 1)[1].split(
                            "<WaitPllLock>:\n", 1
                        )[0]
                        calls = re.findall(
                            r"^\s*([a-f0-9]+):\s+[a-f0-9]{8}\s+bl\s+.*<WaitPllLock>$",
                            clock,
                            re.MULTILINE,
                        )
                        if not calls:
                            raise ValueError("missing pixel PLL call site")
                        debug.stop_at(FLASH_BASE + fixup + int(calls[-1], 16))
                        register = int.from_bytes(
                            bytes.fromhex(debug.packet("pc")), "little"
                        )
                        if register != 0x800000001FE004C0:  # LoongArch t0 (r12)
                            raise ValueError(f"unexpected PLL address {register:#x}")
                    debug.stop_at(FLASH_BASE + branch)
                    # CPU has just sampled the device status. Model the last
                    # failed poll without waiting millions of emulated cycles.
                    for register, value in ((4, 0), (counter, 1)):
                        debug.expect_ok(
                            f"P{register:x}=" + value.to_bytes(8, "little").hex()
                        )
                    target = (
                        "SecCoreStartupWithStack" if tag == "pix1" else "PreMemHalt"
                    )
                    # The BSP returns to direct addressing after DDR comes up.
                    base = 0x1C000000 if tag == "pix1" else FLASH_BASE
                    debug.stop_at(base + fixup + symbol(disassembly, target))
                    data = log.read_bytes()
                    if notice not in data or (b"DDR returned" in data) != (
                        tag == "pix1"
                    ):
                        raise ValueError(f"unexpected {tag} trace in {log}")
                    print(
                        f"PASS {tag}: branch {FLASH_BASE + branch:#x}, {target}, {notice.decode()}",
                        flush=True,
                    )
                finally:
                    debug.leave()
            finally:
                qemu.terminate()
                qemu.wait(8)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for option in ("firmware", "symbols", "qemu", "output"):
        parser.add_argument(
            "--" + option, type=lambda value: Path(value).resolve(), required=True
        )
    parser.add_argument("--objdump", default="loongarch64-linux-gnu-objdump")
    run(parser.parse_args())
