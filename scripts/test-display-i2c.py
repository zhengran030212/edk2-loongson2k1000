#!/usr/bin/env python3
"""Exercise the Education Pi HDMI control path using private ls2k I2C register fixtures."""

import argparse
import json
import socket
import subprocess
import tempfile
import time
from contextlib import ExitStack
from pathlib import Path

I2C_BASES = (0x1FE21000, 0x1FE21800)
SII_ADDRESS = 0x39


def connect(path, process):
    deadline = time.monotonic() + 8
    while time.monotonic() < deadline:
        if process.poll() is not None:
            raise RuntimeError(f"QEMU exited with status {process.returncode}")
        client = socket.socket(socket.AF_UNIX)
        try:
            client.connect(str(path))
        except (FileNotFoundError, ConnectionRefusedError):
            client.close()
            time.sleep(0.05)
        else:
            client.settimeout(10)
            return client
    raise TimeoutError(path)


def qmp(stream, command, **arguments):
    stream.write(
        json.dumps({"execute": command, "arguments": arguments}).encode() + b"\n"
    )
    while True:
        reply = json.loads(stream.readline())
        if "error" in reply:
            raise RuntimeError(f"{command}: {reply['error']}")
        if "return" in reply:
            return reply["return"]


def qtest(stream, command):
    stream.write(command.encode() + b"\n")
    while True:
        reply = stream.readline().split()
        if reply[:1] == [b"IRQ"]:
            continue
        if reply[:1] != [b"OK"]:
            raise RuntimeError(f"qtest {command}: {reply}")
        return int(reply[1], 16) if len(reply) > 1 else None


class I2cBus:
    def __init__(self, stream, base):
        self.stream = stream
        self.base = base

    def write(self, offset, value):
        qtest(self.stream, f"writeb {self.base + offset:#x} {value:#x}")

    def read(self, offset):
        return qtest(self.stream, f"readb {self.base + offset:#x}")

    def send(self, byte, command):
        self.write(3, byte)
        self.write(4, command)
        status = self.read(4)
        if status & 2:
            raise RuntimeError(f"I2C byte in flight, status {status:#x}")
        return not status & 0x80

    def select(self, address=SII_ADDRESS):
        ack = self.send(address << 1, 0x90)
        self.write(4, 0x40)
        return ack

    def register(self, offset, value=None):
        try:
            if not self.send(SII_ADDRESS << 1, 0x90) or not self.send(offset, 0x10):
                raise RuntimeError(f"no acknowledgement for register {offset:#x}")
            if value is None:
                if not self.send(SII_ADDRESS << 1 | 1, 0x90):
                    raise RuntimeError("repeated START failed")
                self.write(4, 0x28)
                return self.read(3)
            if not self.send(value, 0x10):
                raise RuntimeError(f"write failed at {offset:#x}")
        finally:
            self.write(4, 0x40)


def set_address(control, device, address):
    for prop, value in (("realized", False), ("address", address), ("realized", True)):
        qmp(control, "qom-set", path=device, property=prop, value=value)


def attach_registers(control, bus, address=SII_ADDRESS, original=0x22):
    # This vendor QEMU already has a DS1338 at 0x22 on each I2C controller.
    # Its battery-backed RAM covers registers 0x1a–0x1e. Move one onto the
    # expected address in this stopped VM. Verify the physical MMIO bus by ACK.
    bus.write(2, 0x80)
    if bus.select(address):
        raise RuntimeError(f"{address:#x} is already occupied in the model")
    root = "/machine/unattached"
    for child in qmp(control, "qom-list", path=root):
        if child["type"] != "child<ds1338>":
            continue
        path = f"{root}/{child['name']}"
        if qmp(control, "qom-get", path=path, property="address") != original:
            continue
        set_address(control, path, address)
        if bus.select(address):
            return
        set_address(control, path, original)
    raise RuntimeError("cannot attach register fixture to selected I2C bus")


def stop(process):
    if process.poll() is None:
        process.terminate()
        try:
            process.wait(5)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait()


def exercise(args, number, chip_id):
    name = f"i2c{number}" if chip_id == 0xB0 else "wrong-id"
    output = args.output / name
    output.mkdir()
    trace = output / "uart.log"
    with tempfile.TemporaryDirectory() as temporary, ExitStack() as stack:
        work = Path(temporary)
        (work / "spi").write_bytes(args.firmware.read_bytes().ljust(16 << 20, b"\xff"))
        qemu = subprocess.Popen(
            [
                args.qemu,
                "-M",
                "ls2k",
                "-smp",
                "2",
                "-m",
                "2G",
                "-net",
                "none",
                "-S",
                "-display",
                "none",
                "-serial",
                f"file:{trace}",
                "-monitor",
                "none",
                "-qmp",
                "unix:qmp,server,nowait",
                "-qtest",
                "unix:qtest,server,nowait",
                "-qtest-log",
                "/dev/null",
                "-drive",
                "if=pflash,format=raw,file=spi",
            ],
            cwd=work,
            stdout=subprocess.DEVNULL,
            # The vendor build traces every display access to stderr.
            # Guest UART and the independent I2C readback carry the results.
            stderr=subprocess.DEVNULL,
        )
        stack.callback(stop, qemu)
        streams = []
        for endpoint in ("qmp", "qtest"):
            client = stack.enter_context(connect(work / endpoint, qemu))
            streams.append(stack.enter_context(client.makefile("rwb", buffering=0)))
        control, registers = streams
        json.loads(control.readline())
        qmp(control, "qmp_capabilities")
        base = I2C_BASES[number]
        bus = I2cBus(registers, base)
        attach_registers(control, bus)
        initial = {0x1B: chip_id, 0x1C: 9, 0x1D: 1, 0x1E: 0xA3, 0x1A: 0x18}
        for reg, value in initial.items():
            bus.register(reg, value)
        if any(bus.register(reg) != value for reg, value in initial.items()):
            raise ValueError("register fixture initialization failed")
        qmp(control, "cont")
        deadline = time.monotonic() + 90
        while time.monotonic() < deadline:
            data = trace.read_bytes()
            if b"GOP ready (1024x768-32)" in data:
                break
            if qemu.poll() is not None:
                raise RuntimeError(f"QEMU exited during boot, see {trace}")
            time.sleep(0.2)
        else:
            raise TimeoutError(trace)
        qmp(control, "stop")
        supported = chip_id == 0xB0
        marker = (
            f"sii9022 at {base:x}, id b0 09 01"
            if supported
            else "sii9022a unavailable on i2c0/i2c1"
        ).encode()
        dvo1 = int(not supported)  # Both SiI control paths use DVO0 on Education Pi.
        if (
            marker not in data.lower()
            or f"pixel outputs DVO0=1 DVO1={dvo1}".encode() not in data
        ):
            raise ValueError(f"unexpected encoder or output selection, see {trace}")
        expected = {**initial, 0x1E: 0xA0, 0x1A: 0x00} if supported else initial
        observed = {reg: bus.register(reg) for reg in expected}
        if observed != expected:
            raise ValueError(f"expected {expected}, read {observed}")
        print(
            f"PASS {name}: ID {chip_id:#04x}, power {observed[0x1E]:#04x}, "
            f"control {observed[0x1A]:#04x}, DVO0=1 DVO1={dvo1}, GOP 1024x768",
            flush=True,
        )


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for option in ("qemu", "firmware", "output"):
        parser.add_argument(
            "--" + option, type=lambda path: Path(path).resolve(), required=True
        )
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=False)
    for bus_number, identity in ((0, 0xB0), (1, 0xB0), (0, 0x41)):
        exercise(args, bus_number, identity)
