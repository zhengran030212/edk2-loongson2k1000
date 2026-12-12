"""Boot a distribution ISO or an EFI disk through the LS2K1000LA DDR handoff."""

import argparse
import hashlib
import os
import re
import select
import socket
import subprocess
import sys
import tempfile
import time
from contextlib import ExitStack
from pathlib import Path

from checkpoint import DDR_CALL, after_ddr

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
from check_board_image import check as check_board_image

# Checkpoint addresses depend on the code executing before DDR returns.
# Pin the entire reset window. A new DXE payload can then run at a verified
# handoff after the image validator has checked both firmware volumes.
RESET_CHECKPOINTS = {
    "e0ace11c7ed0ffdd275ca5bef8caf96f4e6447980a6da706af485f30ae296f0c": 0x900000001C002124,
    "ba68ec569ed9ce52531300effb7a2b8fe2456cf8f5b2501b6ed6f0e90de64fe1": 0x900000001C002124,
    "11cb548a88987fb4ddb55c0e7bda2a44b400584b1f2f2831a2ce9a042237d3da": 0x900000001C002124,
    "9de1515464ac5bb7fb04c2e0c0ba43e99ea5cd05424b428afaa3e204ddb9d4e1": 0x900000001C002124,
    "dad78cbc0cd8d782af432e4014ceb0ce1771cc1b66833d95326eeeba2a3d6691": 0x900000001C002128,
    "8eb2e467753627246acd1e794c80175633a94382ff44d71757ccfa5367d359f3": 0x900000001C002128,
    "a12c91d3273790fc4d267ad95e72f325ac7ed6b22aae75cc1e207b814e1e0b09": DDR_CALL,
    "86377429feb9f758bbbe9cbb39095a6eac9b3b7cd3d0fc28433b14cdf986baee": 0x900000001C002128,
}
DONOR_SHA = "62b59369ae4ac5f9947c5e6a0accb5d16c89afba97ce4c5a6f698fb4edfc2f5d"
MEDIA_SHA = {
    "openwrt": "72d6b9513db3bc6f59d27803172075a3965b2dc263063c607868b6f9eddcecc1",
    "debian": "c0d090c3427fbd731fe1359369216f76d18392e45a7ef9dd34f1bfacbb28ed0d",
    "alpine": "4a5eeb5672b690cf7f537caec9b34678883a13dfbc911162cb4d33c878dd7455",
}
ESCAPE = re.compile(rb"\x1b\[[0-?]*[ -/]*[@-~]")


def require_hash(path, expected):
    with path.open("rb") as stream:
        actual = hashlib.file_digest(stream, "sha256").hexdigest()
    if actual != expected:
        raise ValueError(f"{path}: expected {expected}, got {actual}")


def launch(stack, command, directory, environment, log):
    process = subprocess.Popen(
        command,
        cwd=directory,
        env=environment,
        stdin=subprocess.DEVNULL,
        stdout=subprocess.DEVNULL,
        stderr=stack.enter_context(log.open("wb")),
    )

    def stop():
        if process.poll() is None:
            process.terminate()
        try:
            process.wait(timeout=5)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait()

    stack.callback(stop)
    return process


def await_socket(path, process):
    for _ in range(150):
        if process.poll() is not None:
            raise RuntimeError(f"emulator exited with {process.returncode}")
        if path.is_socket():
            return
        time.sleep(0.1)
    raise TimeoutError(path)


def boot(args):
    firmware = args.firmware.read_bytes()
    check_board_image(firmware)
    firmware_sha = hashlib.sha256(firmware).hexdigest()
    reset_sha = hashlib.sha256(firmware[:0x100000]).hexdigest()
    if reset_sha not in RESET_CHECKPOINTS:
        raise ValueError(f"no verified DDR checkpoint for reset window {reset_sha}")
    require_hash(args.donor, DONOR_SHA)
    buildroot = args.kind == "buildroot"
    alpine = args.kind == "alpine"
    openwrt = args.kind == "openwrt"
    media = args.disk or args.iso
    if args.kind in MEDIA_SHA:
        media_sha = MEDIA_SHA[args.kind]
        require_hash(media, media_sha)
    else:
        with media.open("rb") as stream:
            media_sha = hashlib.file_digest(stream, "sha256").hexdigest()
    if buildroot:
        state = "await-login"
        login_prompt, shell_prompt = b"ls2k-buildroot login:", b"# "
        query = (
            b'uname -rm; . /etc/os-release; echo "$ID"; cat /sys/firmware/efi/fw_platform_size; '
            b"cat /proc/device-tree/model; echo; p0=$(devmem 0x1fe004b8 32) && "
            b'p1=$(devmem 0x1fe004c8 32) && printf "\\nPIX0=%s PIX1=%s\\n" "$p0" "$p1"'
        )
        identity = (b"6.12.62 loongarch64", b"\nbuildroot\r")
    elif openwrt:
        # The published GRUB entry already includes the board's serial console.
        state = "activate-console"
        shell_prompt = rb"(?m)^root@[^:\r\n]+:[^#\r\n]*# ?"
        query = (
            b'uname -rm; . /etc/openwrt_release; cat /sys/firmware/efi/fw_platform_size; '
            b'cat /proc/device-tree/model; echo; cat /sys/devices/system/cpu/online; '
            b"awk '$2 == \"/\" {print $3}' /proc/mounts; "
            b'if test -L /sys/bus/platform/devices/1fff0220.spi/driver; then echo "SPI0 bound"; '
            b'else echo "SPI0 unbound"; fi; '
            b'ubus -t 15 wait_for system && ubus call system board | jsonfilter -e "@.release.target"; '
            b'printf "\\nOWRT %s %s\\n" "$DISTRIB_RELEASE" "$DISTRIB_TARGET"'
        )
        identity = (
            b"\n6.12.112 loongarch64\r",
            b"\n0-1\r",
            b"\next4\r",
            b"\nloongarch64/generic\r",
            b"\nOWRT 25.12.6 loongarch64/generic\r",
        )
    else:
        state = "menu"
        kernel = "/boot/vmlinuz-lts" if alpine else "/linux"
        initrd = "/boot/initramfs-lts" if alpine else "/initrd.gz"
        arguments = "console=ttyS0,115200 earlycon=uart8250,mmio,0x1fe20000"
        arguments += (
            " modules=loop,squashfs,sd-mod,usb-storage" if alpine else " DEBIAN_FRONTEND=text"
        )
        commands = [f"linux {kernel} {arguments}", f"initrd {initrd}", "boot"]
        login_prompt, shell_prompt = b"localhost login:", b"localhost:~#"
        query = (
            b"uname -rm; cat /etc/alpine-release /sys/firmware/efi/fw_platform_size; "
            b"cat /proc/device-tree/model; echo; cat /sys/devices/system/cpu/online"
        )
        identity = (b"7.3.7-1-lts loongarch64", b"\n3.25.0\r", b"\n0-1\r")
    identity += (b"\n64\r", b"Loongson-2K1000LA Education Board\x00")
    args.output.mkdir(parents=True, exist_ok=False)
    with (
        tempfile.TemporaryDirectory(prefix="edu-boot-") as temporary,
        ExitStack() as stack,
    ):
        work = Path(temporary)
        (work / "spi").write_bytes(firmware.ljust(16 << 20, b"\xff"))
        (work / "board.fd").write_bytes(firmware)
        (work / "media").symlink_to(media)
        media_type = "disk" if args.disk else "cdrom"
        # OpenWrt mounts its ext4 root read-write. Each run gets a disposable overlay.
        media_access = "snapshot=on" if openwrt else "readonly=on"
        common = ["-smp", "2", "-m", "2G", "-net", "none", "-display", "none"]
        env = os.environ.copy()
        donor = launch(
            stack,
            [
                args.donor,
                "-M",
                "ls2k",
                *common,
                "-S",
                "-gdb",
                "unix:donor-gdb,server,nowait",
                "-monitor",
                "unix:donor-hmp,server,nowait",
                "-serial",
                f"file:{args.output / 'ddr.log'}",
                "-qtest",
                "unix:devices,server,nowait",
                "-qtest-log",
                "/dev/null",
                "-drive",
                "if=pflash,format=raw,file=spi",
            ],
            work,
            env,
            args.output / "peripherals.log",
        )
        await_socket(work / "devices", donor)
        env["EDU_QTEST"] = str(work / "devices")
        server = stack.enter_context(socket.socket(socket.AF_UNIX))
        server.bind(str(work / "uart"))
        server.listen(1)
        server.settimeout(15)
        guest = launch(
            stack,
            [
                args.fixture,
                "-M",
                "edu-fixture,memory-backend=ram",
                "-object",
                "memory-backend-file,id=ram,size=2G,mem-path=cpu.ram,share=on",
                "-bios",
                "board.fd",
                *common,
                "-S",
                "-gdb",
                "unix:cpu-gdb,server,nowait",
                "-monitor",
                "unix:hmp,server,nowait",
                "-serial",
                "unix:uart",
                "-serial",
                "null",
                "-serial",
                "null",
                "-serial",
                f"file:{args.output / 'uart3.log'}",
                "-device",
                "pci-ohci,id=oh0,addr=4.0,multifunction=on",
                "-device",
                "usb-ehci,id=ehci,addr=4.1",
                "-device",
                "pci-ohci,id=oh2,addr=4.2",
                "-drive",
                f"if=none,id=os,format=raw,{media_access},media={media_type},file=media",
                "-device",
                "usb-storage,drive=os,bus=ehci.0",
                "-device",
                "usb-kbd,bus=ehci.0",
            ],
            work,
            env,
            args.output / "cpu.log",
        )
        uart, _ = server.accept()
        stack.callback(uart.close)
        monitor = stack.enter_context(socket.socket(socket.AF_UNIX))
        monitor.connect(str(work / "hmp"))
        # QEMU's GDB stub resumes the donor on disconnect. Keep it halted while serving device reads.
        debugger = after_ddr(work, args.output, RESET_CHECKPOINTS[reset_sha])
        with (args.output / "checkpoint.txt").open("a") as log:
            log.write(f"Reset window SHA-256 {reset_sha}\nFirmware SHA-256 {firmware_sha}\n")
            log.write(f"Boot media SHA-256 {media_sha}\n")
        stack.callback(debugger.leave)
        buffer = b""
        next_key = 0
        deadline = time.monotonic() + args.timeout
        with (args.output / "uart.log").open("wb") as log:
            while time.monotonic() < deadline:
                if guest.poll() is not None:
                    raise RuntimeError(f"CPU emulator exited with {guest.returncode}")
                if select.select([uart], [], [], 0.1)[0]:
                    chunk = uart.recv(65536)
                    if not chunk:
                        raise RuntimeError("UART disconnected")
                    log.write(chunk)
                    log.flush()
                    buffer = (buffer + chunk)[-64000:]
                if re.search(rb"UBSAN: [^\r\n]*arch/loongarch/kernel/cpu-probe\.c:", buffer):
                    raise RuntimeError("guest CPU capability probe raised UBSAN")
                if buildroot and re.search(rb"clk_pix[01]: Zero divisor", buffer):
                    raise RuntimeError("guest clock driver read a zero pixel divisor")
                if b"Kernel panic" in buffer:
                    raise RuntimeError("guest kernel panic")
                if state == "menu" and (
                    b"Press enter" in buffer
                    or b"will be executed automatically" in buffer
                ):
                    state = "interrupt"
                    next_key = time.monotonic() + 0.4
                if state == "interrupt" and time.monotonic() >= next_key:
                    if b"grub>" in buffer:
                        state = "commands"
                    else:
                        monitor.sendall(b"sendkey c\n")
                        next_key = time.monotonic() + 1
                if state == "commands" and b"grub>" in buffer:
                    uart.sendall(b"\x15 " + commands.pop(0).encode() + b"\r")
                    buffer = b""
                    if not commands:
                        state = "await-login" if alpine else "installer"
                if (
                    state == "installer"
                    and b"English [*]" in ESCAPE.sub(b"", buffer)
                    and b"Prompt:" in buffer
                ):
                    uart.sendall(b"2\r")
                    state = "location"
                    buffer = b""
                if state == "location" and b"Select your location" in ESCAPE.sub(
                    b"", buffer
                ):
                    return
                if state == "activate-console" and b"Please press Enter to activate this console" in buffer:
                    uart.sendall(b"\r")
                    state = "shell"
                    buffer = b""
                if state == "await-login" and login_prompt in buffer:
                    uart.sendall(b"root\r")
                    state = "shell"
                    buffer = b""
                if state == "shell" and re.search(shell_prompt, ESCAPE.sub(b"", buffer)):
                    uart.sendall(query + b"\r")
                    state = "identity"
                    buffer = b""
                if state == "identity" and all(item in buffer for item in identity):
                    if buildroot:
                        fields = re.search(
                            rb"(?m)^PIX0=0x([0-9a-fA-F]{8}) PIX1=0x([0-9a-fA-F]{8})\r?$", buffer
                        )
                        if fields is None:
                            continue
                        if not all(0 < int(field, 16) < 64 for field in fields.groups()):
                            raise ValueError(f"unexpected pixel divider readbacks: {fields.groups()}")
                    return
        raise TimeoutError(f"timeout at {state}; see {args.output / 'uart.log'}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("kind", choices=[*MEDIA_SHA, "buildroot"])
    media = parser.add_mutually_exclusive_group(required=True)
    media.add_argument("--iso", type=lambda path: Path(path).resolve())
    media.add_argument("--disk", type=lambda path: Path(path).resolve())
    for name in ("firmware", "donor", "fixture", "output"):
        parser.add_argument(
            "--" + name, type=lambda path: Path(path).resolve(), required=True
        )
    parser.add_argument("--timeout", type=int, default=240)
    args = parser.parse_args()
    if (args.kind in ("buildroot", "openwrt")) != (args.disk is not None):
        parser.error("Buildroot and OpenWrt use --disk; Debian and Alpine use --iso")
    boot(args)
    print(f"PASS {args.kind}: {args.output / 'uart.log'}")


if __name__ == "__main__":
    main()
