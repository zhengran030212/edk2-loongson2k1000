#!/usr/bin/env python3
"""Check the Education Pi's two pixel divider registers across reset and SEC."""

import argparse
import hashlib
import os
import socket
import tempfile
import time
from contextlib import ExitStack
from pathlib import Path

from checkpoint import Debug, read_prompt
from run import DONOR_SHA, RESET_CHECKPOINTS, await_socket, launch, require_hash

PIX0 = 0x1FE004B8
PIX1 = 0x1FE004C8


def verify(args):
    firmware = args.firmware.read_bytes()
    reset_sha = hashlib.sha256(firmware[:0x100000]).hexdigest()
    require_hash(args.donor, DONOR_SHA)
    ddr_call = RESET_CHECKPOINTS[reset_sha]
    args.output.mkdir(parents=True, exist_ok=False)
    common = ["-S", "-m", "2G", "-smp", "2", "-display", "none", "-serial", "none", "-net", "none"]
    with tempfile.TemporaryDirectory() as temp, ExitStack() as stack:
        work = Path(temp)
        (work / "spi").write_bytes(firmware.ljust(16 << 20, b"\xff"))
        env = os.environ.copy()
        donor = launch(stack, [
            args.donor, "-M", "ls2k", *common, "-drive", "if=pflash,format=raw,file=spi",
            "-qtest", "unix:devices,server,nowait", "-qtest-log", "/dev/null",
        ], work, env, args.output / "donor.log")
        await_socket(work / "devices", donor)
        env["EDU_QTEST"] = str(work / "devices")
        guest = launch(stack, [
            args.fixture, "-M", "edu-fixture", *common, "-bios", args.firmware,
            "-qtest", "unix:clocks,server,nowait", "-qtest-log", "/dev/null",
            "-gdb", "unix:debug,server,nowait", "-monitor", "unix:hmp,server,nowait",
        ], work, env, args.output / "fixture.log")
        await_socket(work / "clocks", guest)
        bus = stack.enter_context(socket.socket(socket.AF_UNIX))
        bus.settimeout(5)
        bus.connect(str(work / "clocks"))
        channel = stack.enter_context(bus.makefile("rwb", buffering=0))

        def access(command):
            channel.write((command + "\n").encode())
            tokens = channel.readline().split()
            if not tokens or tokens[0] != b"OK":
                raise OSError(f"qtest {command}: {tokens!r}")
            return int(tokens[1], 0) if len(tokens) == 2 else None

        def check(label, expected):
            for width in ("l", "q"):
                observed = tuple(access(f"read{width} {addr:#x}") for addr in (PIX0, PIX1))
                if observed != expected:
                    raise ValueError(f"{label}: {width} -> {observed}, expected {expected}")
            print(f"{label}: PIX0={expected[0]}, PIX1={expected[1]} (32- and 64-bit reads)", flush=True)

        print(f"UEFI.fd SHA-256 {hashlib.sha256(firmware).hexdigest()}")
        check("cold reset", (0, 0))
        debug = Debug(work / "debug")
        stack.callback(debug.leave)
        debug.stop_at(ddr_call)
        # ClkSettingAsm programs PIX0_DIV_L2 and PIX1_DIV_L2 in both pinned reset images.
        check(f"firmware at DDR call {ddr_call:#x}", (20, 20))
        access(f"writel {PIX0:#x} 0x13")
        check("write PIX0", (19, 20))
        access(f"writeq {PIX1:#x} 0x18")
        check("write PIX1", (19, 24))
        access(f"writeb {PIX0:#x} 0xc5")
        access(f"writel {PIX1 + 4:#x} 0xffffffff")
        check("six-bit field and reserved upper word", (5, 24))
        monitor = stack.enter_context(socket.socket(socket.AF_UNIX))
        monitor.settimeout(5)
        monitor.connect(str(work / "hmp"))
        read_prompt(monitor)
        monitor.sendall(b"system_reset\n")
        read_prompt(monitor)
        deadline = time.monotonic() + 3
        while access(f"readl {PIX0:#x}") != 0 and time.monotonic() < deadline:
            time.sleep(0.02)
        check("system reset", (0, 0))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("fixture", "donor", "firmware", "output"):
        parser.add_argument("--" + name, required=True, type=lambda value: Path(value).resolve())
    verify(parser.parse_args())
