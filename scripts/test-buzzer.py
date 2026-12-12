#!/usr/bin/env python3
"""Observe GPIO39 stores in the actual board FD with the LoongsonLab ls2k model."""

import argparse
import csv
import hashlib
import importlib
from pathlib import Path
import re
import struct
import subprocess

premem = importlib.import_module("test-premem")
read = premem.read_reg
write = premem.write_reg
MAPPED = premem.FLASH_BASE
DIRECT = 0x1C000000
GPIO = 0x1FE00500
UC = 0x8000000000000000
RATE = 100_000_000  # CPUCFG frequency in the LoongsonLab model
PITCHES = (2000, 2400, 2700, 3000, 4000)


def half_ticks(hz):
    return (RATE + hz) // (2 * hz)


def note_ticks(halves, remaining):
    # Independent expectation for 64/80/56 ms at 2/2.7/3 kHz.
    scale = halves // 1024
    pos = halves - remaining - 1
    if pos < 256 * scale:
        return half_ticks(2000)
    if pos < 688 * scale:
        return half_ticks(2700)
    return half_ticks(3000)


def check(condition, message):
    if not condition:
        raise ValueError(message)


def stop(d, target):
    d.stop_at(target)
    check(read(d, 32) == target, f"unexpected stop before {target:#x}")


def step(d):
    check(d.packet("s").startswith(("T05", "S05")), "single-step failed")


def regs(d):
    return struct.unpack("<33Q", bytes.fromhex(d.packet("g"))[:264])


def guards(d, enable, base):
    for offset in (4, 20):
        d.expect_ok(f"{'Z' if enable else 'z'}2,{base + offset:x},4")


def store(d, base, offset):
    """This QEMU stops *before* st.w. Decode the actual value and destination."""
    guards(d, True, base)
    reply = d.packet("c")
    guards(d, False, base)
    address = base + offset
    check(f"watch:{address:016x};" in reply, f"expected write to {address:#x}, got {reply}")
    r = regs(d)
    pc = r[32]
    ins = int.from_bytes(bytes.fromhex(d.packet(f"m{pc:x},4")), "little")
    check(ins >> 22 == 0xA6, f"not st.w at {pc:#x}")
    check(r[(ins >> 5) & 31] + ((ins >> 10) & 4095) == address, "store address")
    value = r[ins & 31] & 0xFFFFFFFF
    step(d)
    return r, value


class Suite:
    def __init__(self, args):
        self.out = args.output
        self.out.mkdir(parents=True, exist_ok=False)
        self.qemu = args.qemu
        self.disk = args.probe_disk
        self.image = args.firmware.read_bytes()
        print("FD SHA-256", hashlib.sha256(self.image).hexdigest(), flush=True)
        self.asm = subprocess.check_output([args.objdump, "-d", args.symbols], text=True)
        self.fix = 0x2000 - premem.symbol(self.asm, "_ModuleEntryPoint")
        self.raw = self.at("LoongsonBeepRaw")
        self.reset = self.at("LoongsonBeepReset")
        self.probe = self.at("LoongsonBeepProbe")
        self.hold = self.insn(r"beqz\s+\$a2,", "LoongsonBeepRaw")
        self.latch = self.insn(r"st.w\s+\$t0, \$t1, 20", "LoongsonBeepRaw")
        self.ret = self.insn(r"ret\b", "LoongsonBeepRaw")
        begin, end = self.probe - MAPPED, self.ret - MAPPED + 4
        self.code = self.image[begin:end]
        for pos in range(begin, end, 4):
            word = int.from_bytes(self.image[pos : pos + 4], "little")
            check(
                re.search(rf"^\s*{pos - self.fix:x}:\s+{word:08x}\b", self.asm, re.M),
                f"FD and assembly differ at {pos:#x}",
            )

    def at(self, name, base=MAPPED):
        return base + self.fix + premem.symbol(self.asm, name)

    def insn(self, pattern, name="_ModuleEntryPoint", base=MAPPED):
        block = self.asm.split(f"<{name}>:\n", 1)[1].split("\n\n", 1)[0]
        match = re.search(r"^\s*([0-9a-f]+):\s+([0-9a-f]{8})\s+" + pattern, block, re.M)
        check(match, f"missing {pattern} in {name}")
        offset = self.fix + int(match[1], 16)
        check(
            int.from_bytes(self.image[offset : offset + 4], "little") == int(match[2], 16),
            f"wrong instruction at {offset:#x}",
        )
        return base + offset

    def session(self, tag, disk=None):
        self.log = self.out / f"{tag}-uart.log"
        return premem.board_session(self.qemu, self.image, self.log, disk)

    def capture(
        self, d, tag, count, halves=1024, direct=False, timed=True, seed=False, reference=None
    ):
        """Count every edge. Guest delay registers are independent of host GDB latency."""
        base = GPIO if direct else UC | GPIO
        if seed:
            # Inject after the reads. The model does not implement every OEN bit.
            stop(d, self.insn(r"bstrins.w\s+\$t0, \$zero, 0x7, 0x7", "LoongsonBeepRaw"))
            write(d, 12, 0xA5A55AFF)
        first, initial = store(d, base, 20)
        delta = first[32] - self.latch
        if tag == "bds" or reference is not None:
            check(0 < first[32] < DIRECT, "expected relocated code in RAM")
        else:
            check(delta == (DIRECT - MAPPED if direct else 0), "wrong SEC alias")
        routine = self.probe + delta
        check(
            bytes.fromhex(d.packet(f"m{routine:x},{len(self.code):x}")) == self.code,
            "running tone routine differs from FD",
        )
        check(initial & 128 == 0, "latch not cleared first")
        if seed:
            stop(d, self.insn(r"ld.w\s+\$t0, \$t1, 4\b", "LoongsonBeepRaw"))
            step(d)
            write(d, 12, 0x5A5AA5F0)
        direction, mask = store(d, base, 4)
        if seed:
            check((initial, mask) == (0xA5A55A7F, 0x5A5AA570), "neighbor bits changed")
        check(mask & 128 == 0, "GPIO39 direction must be output")
        ticks = half_ticks(reference or 2000) if timed else 0
        check(first[11] == (reference or 0), f"{tag} unexpected reference frequency")
        check(first[4:7] == (count, halves, ticks), f"{tag} parameters {first[4:7]}")
        with (self.out / f"{tag}.csv").open("w", newline="") as stream:
            out = csv.writer(stream)
            out.writerow(
                [
                    "pc",
                    "address",
                    "word",
                    "bit7",
                    "segments_left",
                    "halves_left",
                    "target_ticks",
                    "last_elapsed_ticks",
                    "extra_low_halves_before",
                ]
            )
            for state, offset, value in ((first, 20, initial), (direction, 4, mask)):
                out.writerow(
                    [hex(state[32]), hex(base + offset), hex(value), 0, count, "", ticks, "", ""]
                )
            for left in range(count, 0, -1):
                stop(d, self.hold + delta)
                wait = 1 if count == 1 else (1281 if left == count else 769)
                hold = read(d, 7)
                check(hold == wait, f"{tag} wrong low interval before tone")
                if not timed:
                    spin = self.insn(r"lu12i.w\s+\$t4, 2\b", "LoongsonBeepRaw")
                    stop(d, spin + delta + 4)
                    check(read(d, 16) == 8192, "reset loop count changed")
                for remaining in reversed(range(halves)):
                    if timed and reference is None:
                        ticks = note_ticks(halves, remaining)
                    r, value = store(d, base, 20)
                    check((value ^ initial) == (remaining & 1) << 7, "GPIO data mismatch")
                    check(
                        r[4:7] == (left, halves, ticks) and r[15] == remaining,
                        f"{tag} unexpected timer, segment or edge count",
                    )
                    check(not timed or r[18] >= ticks, "premature timer exit")
                    out.writerow(
                        [
                            hex(r[32]),
                            hex(base + 20),
                            hex(value),
                            value >> 7 & 1,
                            left,
                            remaining,
                            ticks,
                            r[18] if timed else "",
                            hold - 1 if remaining == halves - 1 else 0,
                        ]
                    )
        guards(d, True, base)
        stop(d, first[1])
        guards(d, False, base)
        after = regs(d)
        check(
            after[1:4] == first[1:4] and after[22:32] == first[22:32],
            "return address, thread pointer, stack or saved registers changed",
        )
        delay = f"{reference} Hz" if reference else "2000/2700/3000 Hz"
        if not timed:
            delay = "8192 loop iterations/half"
        print(
            f"PASS {tag} PC {first[32]:#x} {count} x {halves // 2} cycles, {delay}, ends low",
            flush=True,
        )

    def normal(self):
        with self.session("normal", self.disk) as d:
            # Confirm bridge enable and external watchdog release before the tone.
            for addr, bits, expected in (
                (UC | 0xFE00001010, 0xFFFFFFFF, 0x1FE20000),
                (UC | 0xFE00001004, 2, 2),
                (UC | 0x1FE00510, 8, 0),
            ):
                watch = f"2,{addr:x},4"
                d.expect_ok("Z" + watch)
                reply = d.packet("c")
                d.expect_ok("z" + watch)
                check(f"watch:{addr:016x};" in reply, "missing bridge or watchdog write")
                r = regs(d)
                ins = int.from_bytes(bytes.fromhex(d.packet(f"m{r[32]:x},4")), "little")
                check(ins >> 22 == 0xA6 and r[ins & 31] & bits == expected, "bridge or watchdog")
                step(d)
            stop(d, self.reset)
            self.capture(d, "reset", 1)
            stop(d, self.at("initserial"))
            check(not self.log.read_bytes(), "UART ran before reset tone")
            self.capture(d, "bds", 1, 2048, direct=True)
            uart = self.log.read_bytes()
            check(b"DDR low/high readback OK" in uart, "missing DDR handoff")
            check(b"BdsDxe.efi" in uart, "boot manager was not loaded")
            if self.disk:
                for index, hz in enumerate(PITCHES, 1):
                    self.capture(d, f"probe-{hz}", 1, hz * 2 // 5, direct=True, reference=hz)
                    check(
                        self.log.read_bytes().count(f"TONE {index}/5  {hz} Hz".encode()) == 1,
                        f"missing EFI listening test marker for {hz} Hz",
                    )
                    check(read(d, 4) == 1, "EFI listening test did not report success")

    def fault(self, tag, routine, counter, notice):
        base = DIRECT if tag == "stack" else MAPPED
        with self.session(tag) as d:
            if tag == "stack":
                stop(d, self.insn(r"bne\s+\$t0, \$t1,", ".LdramReady", DIRECT))
                write(d, 13, read(d, 12) ^ 1)
            else:
                stop(d, self.insn(r"bnez\s+\$a0,", routine))
                write(d, 4, 0)
                write(d, counter, 1)
            stop(d, self.at("PreMemHalt", base))
            check(notice in self.log.read_bytes(), f"missing {tag} UART notice")
            self.capture(d, tag, 2, direct=(base == DIRECT))
            stop(d, self.at("DeadLoop", base))

    def exception(self, nested):
        # Execute a real BREAK in flash. No ROM bytes or handler code are patched.
        match = re.search(r"^\s*([0-9a-f]+):\s+002a0000\s+break\b", self.asm, re.M)
        check(match, "missing BREAK")
        offset = self.fix + int(match[1], 16)
        check(self.image[offset : offset + 4] == bytes.fromhex("00002a00"), "wrong BREAK")
        with self.session("nested" if nested else "exception") as d:
            stop(d, self.at("initserial"))
            write(d, 32, MAPPED + offset)
            stop(d, self.at("PreMemExceptionHandler"))
            stop(d, self.raw)
            if nested:
                write(d, 32, MAPPED + offset)
                guards(d, True, UC | GPIO)
                d.expect_ok(f"Z1,{self.at('PreMemExceptionHandler'):x},4")
            else:
                self.capture(d, "exception", 3)
            stop(d, self.at("DeadLoop"))
            if nested:
                print("PASS second BREAK parked without recursion", flush=True)

    def skip(self, tag, count):
        with self.session(tag) as d:
            stop(d, self.reset)
            caller = read(d, 1)
            guards(d, True, UC | GPIO)
            guards(d, True, GPIO)
            if count is None:
                # GENCFG0 is not latched by the model. Set SDIO after the load.
                stop(d, self.insn(r"bstrpick.w\s+\$t0, \$t0, 0x14, 0x14", "LoongsonBeepRaw"))
                write(d, 12, read(d, 12) | (1 << 20))
            else:
                write(d, 32, self.raw)
                write(d, 4, count)
            stop(d, caller)
            print(f"PASS {tag} returned without GPIO latch or direction writes", flush=True)

    def timer_errors(self):
        with self.session("zero-divisor") as d:
            stop(d, self.reset)
            write(d, 32, self.raw)
            write(d, 4, 1)
            stop(d, self.insn(r"bstrpick.d\s+\$t2, \$t1, 0x1f, 0x10", "LoongsonBeepRaw"))
            write(d, 13, 1)  # CPUCFG.5 with CC_DIV=0, CC_MUL=1
            self.capture(d, "zero-divisor", 1, 256, timed=False)

        with self.session("stalled") as d:
            stop(d, self.reset)
            caller = read(d, 1)
            write(d, 32, self.raw)
            write(d, 4, 1)
            base = UC | GPIO
            for offset, bit in ((20, 0), (4, 0), (20, 128)):
                check(store(d, base, offset)[1] & 128 == bit, "bad timer setup")
            # Simulate the last unsuccessful poll while the output is high.
            stop(d, self.insn(r"bgeu\s+\$t6, \$a2,", "LoongsonBeepRaw"))
            check(read(d, 6) == half_ticks(2000), "expected constant-counter delay")
            write(d, 18, 0)
            write(d, 16, 1)
            for left in reversed(range(1023)):
                state, value = store(d, base, 20)
                check(
                    state[6] == 0 and value & 128 == (left & 1) << 7,
                    "stalled counter did not switch to counted loop",
                )
            guards(d, True, base)
            stop(d, caller)
            print(
                "PASS timer stall at high level switched to counted loop and ended low", flush=True
            )

    def probe_limits(self):
        for hz in (999, 4001):
            with self.session(f"invalid-{hz}") as d:
                stop(d, self.reset)
                caller = read(d, 1)
                guards(d, True, UC | GPIO)
                write(d, 32, self.probe)
                write(d, 4, hz)
                stop(d, caller)
                check(read(d, 4) == 0, "out-of-range probe was accepted")
        print("PASS out-of-range reference tones rejected before driving GPIO", flush=True)
        with self.session("stalled-probe") as d:
            stop(d, self.reset)
            caller = read(d, 1)
            write(d, 32, self.probe)
            write(d, 4, 2700)
            base = UC | GPIO
            for offset, bit in ((20, 0), (4, 0), (20, 128)):
                check(store(d, base, offset)[1] & 128 == bit, "bad reference setup")
            stop(d, self.insn(r"bgeu\s+\$t6, \$a2,", "LoongsonBeepRaw"))
            write(d, 18, 0)
            write(d, 16, 1)
            check(store(d, base, 20)[1] & 128 == 0, "reference left pin high")
            guards(d, True, base)
            stop(d, caller)
            check(read(d, 4) == 0, "invalid reference reported success")
        print("PASS stalled reference muted immediately and returned failure", flush=True)

    def run(self):
        self.normal()
        self.fault("pll", "WaitPllLock", 15, b"PLL lock timeout @ 1fe00480")
        self.fault("ddr", "WaitDdrInitDone", 2, b"DDR init timeout")
        self.fault("stack", None, None, b"DDR stack readback failed")
        self.exception(False)
        self.exception(True)
        self.skip("sdio", None)
        self.skip("zero", 0)
        self.skip("ten", 10)
        self.skip("max-uintn", (1 << 64) - 1)
        with self.session("neighbors") as d:
            stop(d, self.reset)
            self.capture(d, "neighbors", 1, seed=True)
        self.timer_errors()
        self.probe_limits()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for option in ("firmware", "symbols", "qemu", "output"):
        parser.add_argument("--" + option, type=lambda v: Path(v).resolve(), required=True)
    parser.add_argument("--probe-disk", type=Path, help="optional BuzzerCheck USB image")
    parser.add_argument("--objdump", default="loongarch64-linux-gnu-objdump")
    Suite(parser.parse_args()).run()
