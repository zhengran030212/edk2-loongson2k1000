#!/usr/bin/env python3
"""Boot disposable media and verify an interactive EFI Shell or Buildroot session."""

import argparse
import os
from pathlib import Path
import re
import secrets
import selectors
import shutil
import socket
import subprocess
import sys
import tempfile
import time


def command(args, work):
    cmd = [args.qemu, "-M", args.machine, "-m", "2048", "-smp", "2",
           "-display", "none", "-monitor", "none", "-serial", "unix:uart.sock", "-net", "none"]
    if args.linux_disk or args.ddr_disk:
        disk = work / "os.img"
        disk.symlink_to((args.linux_disk or args.ddr_disk).resolve(strict=True))
        device = ("virtio-blk-pci,drive=os" if args.machine == "virt" else
                  "usb-storage,drive=os,bus=usb-bus.2")
        cmd += ["-drive", "if=none,id=os,format=raw,file=os.img,snapshot=on", "-device", device]
    if args.machine == "virt":
        vars_template = args.vars or args.firmware.with_name("QEMU_VARS.fd")
        if vars_template.stat().st_size == 0:
            raise ValueError(f"empty variable template: {vars_template}")
        shutil.copyfile(vars_template, work / "vars.fd")
        # Use local names so commas in the caller's paths are never QEMU options.
        (work / "boot.fd").symlink_to(args.firmware.resolve(strict=True))
        return cmd + ["-cpu", "la464",
                      "-drive", "if=pflash,format=raw,file=boot.fd,readonly=on",
                      "-drive", "if=pflash,format=raw,file=vars.fd"]
    if args.vars:
        raise ValueError("the ls2k machine uses a single SPI chip image")
    flash = work / "spi.bin"
    size = args.firmware.stat().st_size
    if not 0 < size <= 16 * 1024 * 1024:
        raise ValueError("invalid SPI image length")
    if not flash.exists():
        with args.firmware.open("rb") as source, flash.open("wb") as dest:
            shutil.copyfileobj(source, dest)
            dest.write(b"\xff" * (16 * 1024 * 1024 - size))
    return cmd + ["-drive", "if=pflash,format=raw,file=spi.bin"]


def boot(args, work, log, line, expected):
    response = (re.compile(rb"(?:^|[\r\n])" + expected + rb"[\r\n]")
                if expected is not None else re.compile(rb"Shell>"))
    escape = re.compile(rb"\x1b\[[0-?]*[ -/]*[@-~]")
    deadline = time.monotonic() + args.timeout
    window = b""
    sent = False
    logged_in = False
    cmd = command(args, work)
    diagnostic = bytearray()
    (work / "uart.sock").unlink(missing_ok=True)
    with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as listener:
        listener.bind(str(work / "uart.sock"))
        listener.listen(1)
        proc = subprocess.Popen(cmd, cwd=work, stdin=subprocess.DEVNULL,
                                stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
        uart = None
        try:
            with selectors.DefaultSelector() as selector:
                selector.register(listener, selectors.EVENT_READ)
                selector.register(proc.stderr, selectors.EVENT_READ)
                while time.monotonic() < deadline:
                    for key, _ in selector.select(min(1, max(0, deadline - time.monotonic()))):
                        if key.fileobj is listener:
                            uart, _ = listener.accept()
                            selector.unregister(listener)
                            selector.register(uart, selectors.EVENT_READ)
                            continue
                        if key.fileobj is proc.stderr:
                            message = os.read(proc.stderr.fileno(), 65536)
                            if not message:
                                selector.unregister(proc.stderr)
                            elif len(diagnostic) < 4096:
                                diagnostic.extend(message[:4096 - len(diagnostic)])
                            continue
                        data = uart.recv(8192)
                        if not data:
                            raise RuntimeError("QEMU closed the serial port")
                        log.write(data)
                        log.flush()
                        window = (window + data)[-16384:]
                        plain = escape.sub(b"", window)
                        if args.ddr_disk:
                            if b"DDRTEST FAIL" in plain or b"Shell>" in plain:
                                raise RuntimeError("EFI memory diagnostic failed")
                            result = re.search(rb"DDRTEST PASS (\d+) MiB, two passes, status=Success\r?\n", plain)
                            if result:
                                size = re.search(rb"DDRTEST allocated low=(\d+) MiB high=(\d+) MiB", plain)
                                if not size or not (128 <= int(size[1]) <= 208 and int(size[2]) == 1792):
                                    raise RuntimeError("insufficient low/high memory coverage")
                                seeds = re.findall(rb"DDRTEST verified seed=([0-9A-Fa-f]{16})", plain)
                                if int(result[1]) != int(size[1]) + int(size[2]) or [
                                    int(seed, 16) for seed in seeds
                                ] != [0x55AA33CC0FF0A55A, 0xAA55CC33F00F5AA5]:
                                    raise RuntimeError("incomplete memory sweeps")
                                return
                            continue
                        if sent and response.search(plain):
                            return
                        if args.linux_disk:
                            if b"Kernel panic" in plain or b"Shell>" in plain:
                                raise RuntimeError("Buildroot did not reach its login shell")
                            if not logged_in and b"login:" in plain:
                                uart.sendall(b"root\r")
                                logged_in = True
                                window = b""
                                continue
                            prompt = logged_in and b"# " in plain
                        else:
                            prompt = b"Shell>" in plain
                        if not sent and prompt:
                            uart.sendall(line + b"\r")
                            window = b""
                            sent = True
                    if proc.poll() is not None:
                        raise RuntimeError(f"QEMU exited ({proc.returncode}): "
                                           + diagnostic.decode(errors="replace"))
            raise RuntimeError(f"{args.timeout}s elapsed without the expected guest command response")
        finally:
            if proc.poll() is None:
                proc.terminate()
                try:
                    proc.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    proc.kill()
                    proc.wait()
            if uart:
                uart.close()
            proc.stderr.close()


def smoke(args, work, log):
    marker = ("LS2K_" + secrets.token_hex(8)).encode()
    if args.ddr_disk:
        boot(args, work, log, None, None)
        return
    if args.linux_disk:
        checks = [
            b'. /etc/os-release', b'[ "$ID" = buildroot ]', b'[ "$(uname -m)" = loongarch64 ]',
            b'test -d /sys/firmware/efi', b'uname -srmo', b'echo "$PRETTY_NAME"',
            b'cat /sys/firmware/efi/fw_platform_size',
        ]
        if args.machine == "ls2k":
            checks += [b'model=$(cat /proc/device-tree/model)',
                       b'[ "$model" = "Loongson-2K1000LA Education Board" ]', b'echo "$model"']
        # No complete challenge appears in the typed command.
        checks.append(b"printf '\\nLS2K_%s\\n' " + marker[5:])
        boot(args, work, log, b' && '.join(checks), marker)
        return
    if not args.check_nvram:
        boot(args, work, log, b"echo " + marker, marker)
        return

    # The shell's set command creates a nonvolatile environment variable.
    # Start a second QEMU process on the same temporary chip and query it.
    var = b"Ls2kReview"
    boot(args, work, log, b"set " + var + b" " + marker, None)
    boot(args, work, log, b"echo %" + var + b"%", marker)
    chip = (work / "spi.bin").read_bytes()
    image = args.firmware.read_bytes()
    if (chip[:len(image)] != image or
            chip[len(image):0x370000] != b"\xff" * (0x370000 - len(image)) or
            chip[0x400000:] != b"\xff" * (len(chip) - 0x400000)):
        raise RuntimeError("a variable write modified bytes outside the W25Q32 variable area")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("machine", choices=("ls2k", "virt"))
    parser.add_argument("firmware", type=Path)
    parser.add_argument("vars", nargs="?", type=Path)
    parser.add_argument("--qemu", default=os.environ.get("QEMU", "qemu-system-loongarch64"))
    parser.add_argument("--timeout", type=int, default=90)
    parser.add_argument("--log", type=Path)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--linux-disk", type=Path, metavar="ESP_DISK",
                      help="boot an EFI disk, log into Buildroot and check Linux, EFI and the board model")
    mode.add_argument("--ddr-disk", type=Path, metavar="ESP_DISK",
                      help="boot the DdrCheck EFI diagnostic and verify both memory ranges")
    mode.add_argument("--check-nvram", action="store_true",
                        help="cold boot the full ls2k image twice and verify a persistent variable")
    args = parser.parse_args()
    if args.timeout <= 0:
        parser.error("--timeout must be positive")
    if args.log and any(args.log.resolve() == src.resolve() for src in
                        (args.firmware, args.vars or args.firmware.with_name("QEMU_VARS.fd"),
                         args.linux_disk or args.ddr_disk or args.firmware)):
        parser.error("choose a serial log separate from the input images")
    try:
        if args.check_nvram and (args.machine != "ls2k" or args.firmware.stat().st_size != 0x360000):
            raise ValueError("--check-nvram requires a full 0x360000-byte board image")
        if os.sep in args.qemu:
            args.qemu = str(Path(args.qemu).resolve(strict=True))
        with tempfile.TemporaryDirectory(prefix="ls2k-qemu-") as work:
            if args.log:
                with args.log.open("wb") as log:
                    smoke(args, Path(work), log)
            else:
                smoke(args, Path(work), sys.stdout.buffer)
    except (OSError, RuntimeError, ValueError) as exc:
        parser.exit(1, f"{args.machine}: {exc}\n")
    if args.ddr_disk:
        print(f"{args.machine}: EFI memory diagnostic verified low and high pages twice")
    elif args.linux_disk:
        print(f"{args.machine}: entered Buildroot and verified LoongArch64 Linux under EFI")
    else:
        print(f"{args.machine}: EFI shell executed the serial command")
    if args.check_nvram:
        print("W25Q32: variable survived cold boot; firmware and diagnostic sectors match")


if __name__ == "__main__":
    main()
