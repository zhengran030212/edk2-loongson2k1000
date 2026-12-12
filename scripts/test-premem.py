#!/usr/bin/env python3
"""Exercise the actual SEC timeout branches in the LoongsonLab ls2k model."""

import argparse
from contextlib import contextmanager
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


@contextmanager
def board_session(qemu, image, log, disk=None):
    with tempfile.TemporaryDirectory() as temp:
        work = Path(temp)
        (work / "spi").write_bytes(image.ljust(16 << 20, b"\xff"))
        command = [
            qemu,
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
        if disk is not None:
            (work / "probe.img").symlink_to(disk.resolve(strict=True))
            command.extend([
                "-drive", "if=none,id=probe,format=raw,file=probe.img,snapshot=on",
                "-device", "usb-storage,drive=probe,bus=usb-bus.2",
            ])
        process = subprocess.Popen(
            command, cwd=work, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL
        )
        try:
            debug = Debug(work / "debug")
            try:
                debug.packet("qSupported:qXfer:features:read+")
                debug.packet("qXfer:features:read:target.xml:0,fff")
                debug.expect_ok("Hg1")
                yield debug
            finally:
                debug.leave()
        finally:
            process.terminate()
            process.wait(8)


def run(args):
    image = args.firmware.read_bytes()
    disassembly = subprocess.check_output([args.objdump, "-d", args.symbols], text=True)
    fixup = 0x2000 - symbol(disassembly, "_ModuleEntryPoint")
    args.output.mkdir(parents=True, exist_ok=False)
    for tag, routine, counter, notice in (
        ("pll", "WaitPllLock", 15, b"PLL lock timeout @ 1fe00480"),
        ("mem-pll", "WaitPllLock", 15, b"PLL lock timeout @ 1fe00490"),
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
        with board_session(args.qemu, image, log) as debug:
            if tag in ("mem-pll", "pix1"):
                clock = disassembly.split("<ClkSettingAsm>:\n", 1)[1].split(
                    "<WaitPllLock>:\n", 1
                )[0]
                calls = re.findall(
                    r"^\s*([a-f0-9]+):\s+[a-f0-9]{8}\s+bl\s+.*<WaitPllLock>$",
                    clock,
                    re.MULTILINE,
                )
                if len(calls) != 5:
                    raise ValueError("missing pixel PLL call site")
                debug.stop_at(
                    FLASH_BASE + fixup + int(calls[1 if tag == "mem-pll" else -1], 16)
                )
                register = read_reg(debug, 12)
                if register != (
                    0x800000001FE00490 if tag == "mem-pll" else 0x800000001FE004C0
                ):
                    raise ValueError(f"unexpected PLL address {register:#x}")
                if tag == "mem-pll" and args.ddr:
                    # QEMU returns a fixed clock value. Check the two programmed
                    # words held by t1/t2 before WaitPllLock reads the model.
                    low, high = read_reg(debug, 13), read_reg(debug, 14)
                    if (low, high) != (0x4480C000C84, 0x6400001C00006):
                        raise ValueError(f"unexpected DDR PLL words {low:#x}/{high:#x}")
                    print(f"PASS DDR PLL control {low:#x}, dividers {high:#x} (400 MHz target)")
            debug.stop_at(FLASH_BASE + branch)
            # CPU has just sampled the device status. Model the last
            # failed poll without waiting millions of emulated cycles.
            for register, value in ((4, 0), (counter, 1)):
                debug.expect_ok(f"P{register:x}=" + value.to_bytes(8, "little").hex())
            target = "SecCoreStartupWithStack" if tag == "pix1" else "PreMemHalt"
            # The BSP returns to direct addressing after DDR comes up.
            base = 0x1C000000 if tag == "pix1" else FLASH_BASE
            debug.stop_at(base + fixup + symbol(disassembly, target))
            data = log.read_bytes()
            if notice not in data or (b"DDR returned" in data) != (tag == "pix1"):
                raise ValueError(f"unexpected {tag} trace in {log}")
            print(
                f"PASS {tag}: branch {FLASH_BASE + branch:#x}, {target}, {notice.decode()}",
                flush=True,
            )

    if args.ddr:
        check_ddr(args, image, disassembly, fixup)


def read_reg(debug, number):
    return int.from_bytes(bytes.fromhex(debug.packet(f"p{number:x}")), "little")


def write_reg(debug, number, value):
    debug.expect_ok(f"P{number:x}=" + value.to_bytes(8, "little").hex())


def check_ddr(args, image, disassembly, fixup):
    """Exercise the branch instructions in the actual FD, using no patched guest code."""

    def address(name):
        return FLASH_BASE + fixup + symbol(disassembly, name)

    def instruction(pattern):
        matches = re.findall(
            r"^\s*([a-f0-9]+):\s+([a-f0-9]{8})\s+" + pattern,
            disassembly,
            re.MULTILINE,
        )
        if not matches:
            raise ValueError(f"missing SEC instruction {pattern!r}")
        position, word = matches[0]
        offset = fixup + int(position, 16)
        if int.from_bytes(image[offset : offset + 4], "little") != int(word, 16):
            raise ValueError(f"instruction mismatch at {offset:#x}")
        return FLASH_BASE + offset

    # Check both directions of the real gate retry: a failed sample must
    # increment the counter and the next request must keep the new value.
    log = args.output / "gate-retry-uart.log"
    with board_session(args.qemu, image, log) as debug:
        loop = instruction(r"beqz\s+\$a0,.*<glvl_resp_set0_done>")
        debug.stop_at(loop)
        write_reg(debug, 18, 0x4FF)
        for expected in (0x4FF, 0x500):
            if read_reg(debug, 18) != expected:
                raise ValueError(f"gate retries {read_reg(debug, 18):#x}, expected {expected:#x}")
            write_reg(debug, 4, 3)
            if not debug.packet("s").startswith(("S05", "T05")):
                raise ValueError("gate response branch did not execute")
            debug.stop_at(loop if expected == 0x4FF else address("PreMemHalt"))
        require_halt(log, b"DDR leveling failed")
        print(
            "PASS gate retry count survived LVL_DONE and reached its limit", flush=True
        )

    for tag, function, offset, message in (
        ("level-ready", "WaitDdrLevelReady", 0x185, b"DDR LVL_READY timeout"),
        ("level-done", "WaitDdrLevelDone", 0x186, b"DDR LVL_DONE timeout"),
    ):
        log = args.output / f"{tag}-uart.log"
        with board_session(args.qemu, image, log) as debug:
            debug.stop_at(address(function))
            branch = instruction(r"ld.bu\s+\$a0,\s*\$t8,\s*" + str(offset) + r"$")
            debug.stop_at(branch)
            if not debug.packet("s").startswith(("S05", "T05")):
                raise ValueError("leveling status read failed")
            write_reg(debug, 4, 0)
            write_reg(debug, 2, 1)
            debug.stop_at(address("PreMemHalt"))
            require_halt(log, message)
            print(f"PASS {tag} stuck low -> PreMemHalt", flush=True)

    # 0 is the exact byte from the previous board image. Test both
    # alternative lane counts as well as the legacy zero readback.
    for invalid in (0, 1, 3):
        log = args.output / f"width-{invalid}-uart.log"
        with board_session(args.qemu, image, log) as debug:
            debug.stop_at(instruction(r"bne\s+\$a0,\s*\$a1,.*<DdrWidthMismatch>"))
            if read_reg(debug, 4) != 5:
                raise ValueError("controller readback did not select four lanes")
            write_reg(debug, 4, invalid)
            debug.stop_at(address("PreMemHalt"))
            require_halt(log, b"DDR width mismatch")
            print(f"PASS MC[0x1f2]={invalid} rejected before training", flush=True)

    for physical in (0x30000, 0x90030000, 0xFFFFFFF8, 0x90000000):
        log = args.output / f"readback-{physical:x}-uart.log"
        with board_session(args.qemu, image, log) as debug:
            # Corrupt guest memory after *all* stores, before the first read.
            # This includes the aliases exposed by the stock model.
            debug.stop_at(address("DdrProbeRead"))
            # Test the first word of high RAM during the inverted pass.
            inverted = physical == 0x90000000
            if inverted:
                for _ in range(31):
                    if not debug.packet("s").startswith(("S05", "T05")):
                        raise ValueError("first DDR pass did not advance")
                    debug.stop_at(address("DdrProbeRead"))
            location = 0x8000000000000000 | physical
            original = bytes.fromhex(debug.packet(f"m{location:x},8"))
            expected = 0x55AA33CC55AA33CC ^ physical
            if inverted:
                expected ^= (1 << 64) - 1
            if int.from_bytes(original, "little") != expected:
                raise ValueError(f"missing address tag for {physical:#x}")
            corrupt = expected ^ 1
            debug.expect_ok(f"M{location:x},8:" + corrupt.to_bytes(8, "little").hex())
            debug.stop_at(address("PreMemHalt"))
            message = f"DDR readback failed @ {physical:08x} expected {expected:016x} got {corrupt:016x}"
            require_halt(log, message.encode())
            print(f"PASS {message}", flush=True)

    # The stock emulator maps aliases regardless of the XBAR writes. Watch
    # each actual st.d and verify its destination and data independently.
    with board_session(args.qemu, image, args.output / "map-uart.log") as debug:
        xbar = 0x800000001FE02000
        for offset, expected in (
            (0x98, 0),
            (0x198, 0),
            (0x18, 0x80000000),
            (0x58, 0xFFFFFFFF80000000),
            (0x98, 0xF0),
            (0x118, 0x80000000),
            (0x158, 0xFFFFFFFF80000000),
            (0x198, 0xF0),
        ):
            point = f"2,{xbar + offset:x},8"
            debug.expect_ok("Z" + point)
            if "watch:" not in debug.packet("c"):
                raise ValueError(f"missing write to {xbar + offset:#x}")
            pc = int.from_bytes(bytes.fromhex(debug.packet("g"))[256:264], "little")
            insn = int.from_bytes(bytes.fromhex(debug.packet(f"m{pc:x},4")), "little")
            flash_offset = pc - FLASH_BASE
            if insn >> 22 != 0xA7 or image[
                flash_offset : flash_offset + 4
            ] != insn.to_bytes(4, "little"):
                raise ValueError(f"expected st.d in board FD at {pc:#x}")
            actual = read_reg(debug, insn & 31)
            base = read_reg(debug, (insn >> 5) & 31)
            if base + ((insn >> 10) & 0xFFF) != xbar + offset or actual != expected:
                raise ValueError(f"unexpected window write {pc:#x}: {actual:#x}")
            debug.expect_ok("z" + point)
            if not debug.packet("s").startswith(("S05", "T05")):
                raise ValueError("window store did not complete")
            print(
                f"PASS XBAR {pc:#x} st.d {xbar + offset:#x} <- {actual:#x}", flush=True
            )
        debug.stop_at(address("DdrProbeRead"))
        for pass_number in range(2):
            points = [
                0x30000,
                *(0x30000 ^ (1 << i) for i in range(3, 28)),
                0x90030000,
                0xA0030000,
                0xC0030000,
                0x90000000,
                0xFFFFFFF8,
            ]
            for i, physical in enumerate(points):
                if i or pass_number:
                    if not debug.packet("s").startswith(("S05", "T05")):
                        raise ValueError("probe address load did not execute")
                    debug.stop_at(address("DdrProbeRead"))
                value = 0x55AA33CC55AA33CC ^ physical
                if pass_number:
                    value ^= (1 << 64) - 1
                location = 0x8000000000000000 | physical
                data = bytes.fromhex(debug.packet(f"m{location:x},8"))
                if data != value.to_bytes(8, "little"):
                    raise ValueError(f"incorrect probe data at {physical:#x}")
        debug.stop_at(
            0x1C000000 + fixup + symbol(disassembly, "SecCoreStartupWithStack")
        )
        if (
            b"DDR low/high readback OK"
            not in (args.output / "map-uart.log").read_bytes()
        ):
            raise ValueError("DDR memory test marker missing")
        check_controller((args.output / "map-uart.log").read_bytes())
        print("PASS two 31-word sweeps and SEC stack handoff", flush=True)


def check_controller(trace):
    """Compare board setup words, not the model's simulated PHY responses."""
    snapshots = []
    for key, word in re.findall(rb"(?mi)^([0-9a-f]{8}): +([0-9a-f]{16})\b", trace):
        offset = int(key, 16)
        if offset == 0:
            snapshots.append({})
        if snapshots:
            snapshots[-1][offset] = int(word, 16)
    if len(snapshots) != 7 or any(
        sorted(d) != list(range(0, 0x370, 8)) for d in snapshots
    ):
        raise ValueError("expected seven complete 110-word MC snapshots")
    # Snapshot of the board's PMON cold start, before training. Omit
    # status, burst feedback and the interrupt/ECC counter registers.
    expected = {
        0x018: 0x3030303016100001,
        0x140: 0x00030000010F01FF,
        0x150: 0x00000000F0020000,
        0x1C8: 0x110707070C4A4080,
        0x1F0: 0x00080100FF050101,
        0x210: 0x0008010E02000006,
        0x218: 0x0008010E02000006,
        0x220: 0x0008010E02000006,
        0x228: 0x0008010E02000006,
        0x240: 0,
        0x248: 0,
        0x320: 0x0808301000016000,
        0x330: 0x0000011000000400,
        0x340: 0x0030D40000070F01,
        0x350: 0xFFFFFFFFFFFFFFFF,
        0x358: 0x000000000001FFFF,
    }
    before, after = snapshots[0], snapshots[-1]
    for offset, value in expected.items():
        if before[offset] != value:
            raise ValueError(f"MC[{offset:#x}] {before[offset]:#018x} != {value:#018x}")
    changed = [
        lane for lane in range(8)
        if any(before[o] != after[o] for o in range(32 + lane * 32, 64 + lane * 32, 8))
    ]
    if changed != [0, 1, 2, 3]:
        raise ValueError(f"unexpected trained lanes {changed}")
    for lane in changed:
        if (after[0x28 + 32 * lane], after[0x30 + 32 * lane]) != (
            0x0202000002010100, 0x0000000003020202
        ):
            raise ValueError(f"edge timing mismatch on lane {lane}")
    print("PASS 7 x 110 MC words, 16 board settings, four trained byte lanes", flush=True)


def require_halt(log, notice):
    trace = log.read_bytes()
    if (
        notice not in trace
        or b"DDR returned" in trace
        or b"DDR low/high readback OK" in trace
    ):
        raise ValueError(f"unexpected halt trace in {log}: {trace[-190:]!r}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for option in ("firmware", "symbols", "qemu", "output"):
        parser.add_argument(
            "--" + option, type=lambda value: Path(value).resolve(), required=True
        )
    parser.add_argument("--objdump", default="loongarch64-linux-gnu-objdump")
    parser.add_argument(
        "--ddr",
        action="store_true",
        help="check 32-bit DDR training, XBAR and readback errors",
    )
    run(parser.parse_args())
