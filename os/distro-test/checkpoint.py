"""Transfer the verified board firmware at its post-DDR return instruction."""

import hashlib
import os
import re
import socket
import time
from pathlib import Path

DDR_CALL = 0x900000001C002124
RAM_BYTES = 2 << 30


class Debug:
    def __init__(self, path):
        self.s = socket.socket(socket.AF_UNIX)
        self.s.settimeout(45)
        for _ in range(100):
            try:
                self.s.connect(str(path))
                return
            except (ConnectionRefusedError, FileNotFoundError):
                time.sleep(0.06)
        self.s.close()
        raise TimeoutError(path)

    def leave(self):
        self.s.close()

    def packet(self, command):
        data = command.encode()
        self.s.sendall(b"$" + data + b"#" + f"{sum(data) % 256:02x}".encode())
        while True:
            byte = self.s.recv(1)
            if byte == b"$":
                break
            if not byte:
                raise EOFError("GDB connection lost before response")
        reply = bytearray()
        while True:
            byte = self.s.recv(1)
            if byte == b"#":
                break
            if not byte:
                raise EOFError("incomplete GDB response")
            reply.extend(byte)
        check = self.s.recv(2, socket.MSG_WAITALL)
        if int(check, 16) != sum(reply) % 256:
            raise OSError("GDB packet checksum mismatch")
        self.s.sendall(b"+")
        return reply.decode()

    def expect_ok(self, command):
        reply = self.packet(command)
        if reply != "OK":
            raise RuntimeError(f"GDB rejected {command[:30]} ({reply})")

    def stop_at(self, address):
        self.expect_ok("Hg1")
        self.expect_ok(f"Z1,{address:x},4")
        reply = self.packet("c")
        if not reply.startswith(("T05", "S05")):
            raise RuntimeError(f"expected breakpoint, got {reply}")
        self.expect_ok(f"z1,{address:x},4")
        self.expect_ok("Hg1")


def read_prompt(monitor):
    last = b""
    while not last.endswith(b"(qemu) "):
        chunk = monitor.recv(32768)
        if not chunk:
            raise EOFError("QEMU monitor closed")
        last = (last + chunk)[-65536:]
    return last


def copy_ram(work, return_pc):
    snapshot = work / "training.ram"
    with socket.socket(socket.AF_UNIX) as monitor:
        monitor.settimeout(60)
        monitor.connect(str(work / "donor-hmp"))
        read_prompt(monitor)
        monitor.sendall(b"cpu 0\n")
        read_prompt(monitor)
        monitor.sendall(b"info registers\n")
        registers = read_prompt(monitor)
        pc = re.search(rb"(?m)^pc:\s*([0-9a-fA-F]+)", registers)
        if pc is None or int(pc.group(1), 16) != return_pc:
            raise ValueError("donor did not stop at the DDR return instruction")
        # The ls2k model exposes its full 2 GiB RAM at this linear physical alias.
        monitor.sendall(f'pmemsave 0x100000000 0x80000000 "{snapshot}"\n'.encode())
        reply = read_prompt(monitor)
        if not snapshot.is_file() or snapshot.stat().st_size != RAM_BYTES:
            raise OSError(f"short RAM image: {reply[-200:]!r}")
    digest = hashlib.sha256()
    zero = bytes(1 << 20)
    with (
        snapshot.open("rb") as source,
        (work / "cpu.ram").open("r+b", buffering=0) as target,
    ):
        for offset in range(0, RAM_BYTES, len(zero)):
            data = source.read(len(zero))
            digest.update(data)
            if data != zero or os.pread(target.fileno(), len(zero), offset) != zero:
                target.seek(offset)
                target.write(data)
        target.seek(0)
        if hashlib.file_digest(target, "sha256").digest() != digest.digest():
            raise OSError("restored guest RAM differs from the donor snapshot")
    snapshot.unlink()
    return digest.hexdigest()


def after_ddr(work: Path, output: Path, call_pc: int = DDR_CALL):
    return_pc = call_pc + 4
    donor = Debug(work / "donor-gdb")
    cpu = Debug(work / "cpu-gdb")
    try:
        cpu.stop_at(call_pc)
        donor.stop_at(return_pc)
        general_registers = donor.packet("g")[: 32 * 16]
        if len(general_registers) != 32 * 16:
            raise ValueError("short donor register packet")
        original = cpu.packet("g")
        read_pc = 33 * 16

        def pc_hex(value):
            return value.to_bytes(8, "little").hex()

        if original[read_pc : read_pc + 16] != pc_hex(call_pc):
            raise ValueError("CPU fixture stopped at a different instruction")
        # Register 32 (orig_a0) is read-only. The pinned QEMU G-packet handler
        # consumes zero input bytes for it, so PC immediately follows the GPRs.
        cpu.expect_ok("G" + general_registers + pc_hex(return_pc))
        restored = cpu.packet("g")
        if restored[: 32 * 16] != general_registers or restored[
            read_pc : read_pc + 16
        ] != pc_hex(return_pc):
            raise ValueError("BSP registers did not verify")
        checksum = copy_ram(work, return_pc)
        (output / "checkpoint.txt").write_text(
            f"DDR call {call_pc:#x}, return {return_pc:#x}\nVerified GPRs 0 through 31 and PC\nVerified {RAM_BYTES} bytes of RAM, SHA-256 {checksum}\n"
        )
        cpu.s.sendall(b"$c#63")
    except BaseException:
        donor.leave()
        raise
    finally:
        cpu.leave()
    return donor
