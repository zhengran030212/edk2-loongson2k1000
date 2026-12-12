"""Boot a published LoongArch ISO with the verified LS2K1000LA board firmware."""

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
    "a12c91d3273790fc4d267ad95e72f325ac7ed6b22aae75cc1e207b814e1e0b09": DDR_CALL,
    "86377429feb9f758bbbe9cbb39095a6eac9b3b7cd3d0fc28433b14cdf986baee": 0x900000001C002128,
}
DONOR_SHA = "62b59369ae4ac5f9947c5e6a0accb5d16c89afba97ce4c5a6f698fb4edfc2f5d"
MEDIA_SHA = {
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
    for path, digest in (
        (args.donor, DONOR_SHA),
        (args.iso, MEDIA_SHA[args.kind]),
    ):
        require_hash(path, digest)
    args.output.mkdir(parents=True, exist_ok=False)
    alpine = args.kind == "alpine"
    kernel = "/boot/vmlinuz-lts" if alpine else "/linux"
    initrd = "/boot/initramfs-lts" if alpine else "/initrd.gz"
    arguments = "console=ttyS0,115200 earlycon=uart8250,mmio,0x1fe20000"
    arguments += (
        " modules=loop,squashfs,sd-mod,usb-storage"
        if alpine
        else " DEBIAN_FRONTEND=text"
    )
    commands = [f"linux {kernel} {arguments}", f"initrd {initrd}", "boot"]
    with (
        tempfile.TemporaryDirectory(prefix="edu-boot-") as temporary,
        ExitStack() as stack,
    ):
        work = Path(temporary)
        (work / "spi").write_bytes(firmware.ljust(16 << 20, b"\xff"))
        (work / "board.fd").write_bytes(firmware)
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
                f"if=none,id=os,format=raw,readonly=on,media=cdrom,file={args.iso}",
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
        stack.callback(debugger.leave)
        state = "menu"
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
                        state = "installer"
                if (
                    state == "installer"
                    and not alpine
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
                if state == "installer" and alpine and b"localhost login:" in buffer:
                    uart.sendall(b"root\r")
                    state = "login"
                    buffer = b""
                if state == "login" and b"localhost:~#" in buffer:
                    uart.sendall(
                        b"uname -rm; cat /etc/alpine-release /sys/firmware/efi/fw_platform_size; cat /proc/device-tree/model; echo; cat /sys/devices/system/cpu/online\r"
                    )
                    state = "identity"
                    buffer = b""
                if state == "identity" and all(
                    item in buffer
                    for item in (
                        b"7.3.7-1-lts loongarch64",
                        b"\n3.25.0\r",
                        b"\n64\r",
                        b"Loongson-2K1000LA Education Board\x00",
                        b"\n0-1\r",
                    )
                ):
                    return
        raise TimeoutError(f"timeout at {state}; see {args.output / 'uart.log'}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("kind", choices=MEDIA_SHA)
    for name in ("firmware", "iso", "donor", "fixture", "output"):
        parser.add_argument(
            "--" + name, type=lambda path: Path(path).resolve(), required=True
        )
    parser.add_argument("--timeout", type=int, default=240)
    args = parser.parse_args()
    boot(args)
    print(f"PASS {args.kind}: {args.output / 'uart.log'}")


if __name__ == "__main__":
    main()
