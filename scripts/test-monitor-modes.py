#!/usr/bin/env python3
"""Cold boot the unchanged board FD with monitor responses at the ls2k I2C RX latch."""

import argparse
import hashlib
import json
import subprocess
import sys
import tempfile
import time
from contextlib import ExitStack
from importlib import import_module
from pathlib import Path

i2c = import_module("test-display-i2c")
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "os/distro-test"))
Debug = import_module("checkpoint").Debug

# Clock (kHz), H active/start/end/total, V active/start/end/total, sync flags.
VGA = (25175, 640, 656, 752, 800, 480, 490, 492, 525, 0x18)
SVGA = (40000, 800, 840, 968, 1056, 600, 601, 605, 628, 0x1E)
WXGA = (85500, 1366, 1436, 1579, 1792, 768, 771, 774, 798, 0x1A)
HD = (74250, 1280, 1390, 1430, 1650, 720, 725, 730, 750, 0x1E)
FULL_HD = (148500, 1920, 2008, 2052, 2200, 1080, 1084, 1089, 1125, 0x1E)
RECOVERY = (64110, 1024, 1080, 1184, 1344, 768, 769, 772, 795, 0x1E)


def descriptor(t):
    clock, w, hs, he, ht, h, vs, ve, vt, flags = t
    blank, vblank, front, pulse = ht - w, vt - h, hs - w, he - hs
    vfront, vpulse = vs - h, ve - vs
    d = bytearray(18)
    d[:2] = (clock // 10).to_bytes(2, "little")
    d[2:12] = bytes(
        (
            w & 255,
            blank & 255,
            (w >> 8) << 4 | (blank >> 8),
            h & 255,
            vblank & 255,
            (h >> 8) << 4 | (vblank >> 8),
            front & 255,
            pulse & 255,
            (vfront & 15) << 4 | (vpulse & 15),
            (front >> 8) << 6 | (pulse >> 8) << 4 | (vfront >> 4) << 2 | (vpulse >> 4),
        )
    )
    d[17] = flags
    return d


def edid(name):
    block = bytearray(128)
    block[:8] = bytes.fromhex("00ffffffffffff00")
    block[8:12] = bytes.fromhex("312d0100")
    block[16:25] = bytes((1, 36, 1, 4, 0x80, 48, 27, 120, 2))
    block[38:54] = b"\x01\x01" * 8
    timing = {"small": SVGA, "wide": WXGA}.get(name, FULL_HD)
    if name in ("overclock", "cta", "bad-cta"):
        timing = (172800,) + FULL_HD[1:]
    if name == "vga":
        block[35] = 0x20  # 640x480@60 established timing; no detailed descriptor.
    else:
        block[54:72] = descriptor(timing)
    if name in ("small", "wide", "1080p"):
        # Expose another valid size, including a larger secondary mode on small.
        block[72:90] = descriptor(HD)
    if name == "interlaced":
        block[71] |= 0x80
    if name == "invalid-sync":
        block[63] = 255
    extension = bytearray()
    if name in ("cta", "bad-cta"):
        block[126] = 1
        extension = bytearray(128)
        # Native VIC 4 precedes ordinary VIC 16 in the chosen GOP modes,
        # even though VIC 16 appears earlier in this video data block.
        extension[:7] = bytes((2, 3, 7, 0, 0x42, 16, 0x84))
        if name == "bad-cta":
            extension[4] = 0x5F  # Length overruns the data block collection.
        extension[-1] = -sum(extension) & 255
    block[-1] = -sum(block) & 255
    if name == "checksum":
        block[-1] ^= 1
    return bytes(block + extension)


class Monitor:
    """The QEMU 3.1 board has DS1338s, but no attachable DDC EEPROM.

    The original controller executes every START, write, read, NACK and STOP.
    Its two relocated slaves provide address acknowledgement. Only the simulated
    grant and EEPROM data byte replace the RX latch after the controller read.
    """

    def __init__(self, debug, bus, payload):
        self.debug, self.bus, self.payload = debug, bus, payload
        self.point = f"2,{0x8000000000000000 | bus.base + 4:x},1"
        self.address = self.offset = None
        self.reading = self.granted = self.requested = self.done = False
        self.read_lengths = []
        self.video = {}
        self.events = []

    def command(self, value, latch):
        reply = None
        if value == 0x90:
            self.address = latch >> 1
            self.reading = bool(latch & 1)
            if not self.reading:
                self.offset = None
            if self.address == 0x50:
                if not self.granted:
                    raise ValueError(
                        "DDC addressed before the transmitter confirmed grant"
                    )
                if self.reading:
                    if self.offset not in (0, 128):
                        raise ValueError(f"unexpected DDC offset {self.offset}")
                    self.read_lengths.append(0)
        elif value == 0x10:
            if self.offset is None:
                self.offset = latch
            else:
                if self.address != 0x39:
                    raise ValueError("unexpected write to the monitor EEPROM")
                self.video[self.offset] = latch
                if self.offset == 0x1A:
                    self.requested = bool(latch & 4)
                    self.granted = latch & 6 == 6
                    self.events.append(f"CTRL={latch:02x}")
                self.offset += 1
        elif value in (0x20, 0x28):
            if self.address == 0x50:
                n = self.read_lengths[-1]
                if not self.reading or (value == 0x28) != (n == 127):
                    raise ValueError(f"unexpected ACK/NACK at EDID byte {n}")
                reply = self.payload[self.offset]
                self.offset += 1
                self.read_lengths[-1] += 1
            elif self.address == 0x39 and self.offset == 0x1A and self.requested:
                reply = "grant"
        elif value == 0x40:
            if self.address == 0x50 and self.reading and self.read_lengths[-1] != 128:
                raise ValueError("premature downstream STOP")
            self.done = self.address == 0x39 and 0x19 in self.video
            self.address = None
            self.reading = False
        else:
            raise ValueError(f"unknown controller command {value:#x}")
        return reply

    def serve(self):
        d = self.debug
        d.packet("qSupported:qXfer:features:read+")
        d.packet("qXfer:features:read:target.xml:0,fff")
        d.expect_ok("Hg1")
        # The vendor stub stops before the watched st.b. Single-step that
        # instruction without the watchpoint, then supply the slave response.
        for _ in range(850):
            d.expect_ok("Z" + self.point)
            stop = d.packet("c")
            if "watch:" not in stop:
                raise ValueError(f"unexpected CPU stop {stop}")
            state = bytes.fromhex(d.packet("g"))
            pc = int.from_bytes(state[32 * 8 : 33 * 8], "little")
            insn = int.from_bytes(bytes.fromhex(d.packet(f"m{pc:x},4")), "little")
            if insn >> 22 != 0xA4:
                raise ValueError(f"expected st.b at {pc:#x}, got {insn:#x}")
            reg = insn & 31
            command = state[reg * 8]
            reply = self.command(command, self.bus.read(3))
            d.expect_ok("z" + self.point)
            if not d.packet("s").startswith(("T05", "S05")):
                raise RuntimeError("I2C command instruction did not complete")
            if reply == "grant":
                reply = self.bus.read(3) | 2
            if reply is not None:
                self.bus.write(3, reply)
            if self.done:
                return
        raise TimeoutError("TPI configuration did not complete")


def sensor_read(debug, sample):
    """Supply one ADC value after the simulated MMIO load in the USB test."""
    point = "3,800000001fe01510,8"
    debug.expect_ok("Z" + point)
    if "rwatch:" not in debug.packet("c"):
        raise ValueError("expected a thermal MMIO read")
    state = bytes.fromhex(debug.packet("g"))
    pc = int.from_bytes(state[32 * 8 : 33 * 8], "little")
    insn = int.from_bytes(bytes.fromhex(debug.packet(f"m{pc:x},4")), "little")
    if insn >> 22 != 0xA3 and insn >> 24 != 0x26:
        raise ValueError(f"expected ld.d or ldptr.d at the ADC sample, got {insn:#x}")
    debug.expect_ok("z" + point)
    if not debug.packet("s").startswith(("T05", "S05")):
        raise RuntimeError("ADC load did not complete")
    debug.expect_ok(f"P{insn & 31:x}=" + sample.to_bytes(8, "little").hex())


def wait_for(trace, marker, process):
    deadline = time.monotonic() + 90
    while time.monotonic() < deadline:
        data = trace.read_bytes()
        if b"ASSERT [" in data or process.poll() is not None:
            raise RuntimeError(f"board stopped, see {trace}")
        if marker in data:
            return data
        time.sleep(0.08)
    raise TimeoutError(f"{marker!r} in {trace}")


def capture_setup(
    control, io, trace, proc, work, output, w, h, pitch, pipe, expected_dc
):
    i2c.qmp(control, "human-monitor-command", **{"command-line": "sendkey f3"})
    wait_for(trace, b"ModernSetupApp.efi", proc)
    time.sleep(4)
    i2c.qmp(control, "stop")
    screen = output / "f3.ppm"
    i2c.qmp(
        control, "human-monitor-command", **{"command-line": f"screendump {screen}"}
    )
    after_f3 = {reg: i2c.qtest(io, f"readl {pipe + reg:#x}") for reg in expected_dc}
    if after_f3 != expected_dc:
        raise ValueError(f"F3 reprogrammed the selected DC mode: {after_f3}")
    with screen.open("rb") as picture:
        if picture.readline().strip() != b"P6" or picture.readline().split() != [
            str(w).encode(),
            str(h).encode(),
        ]:
            raise ValueError("display surface dimensions differ from GOP")
        if picture.readline().strip() != b"255":
            raise ValueError("unexpected screen pixel format")
        rgb = picture.read()
    # The vendor's HMP PPM writer includes pixman's four-byte row padding.
    row_bytes = w * 3
    if len(rgb) != row_bytes * h:
        row_pitch = (row_bytes + 3) & ~3
        if len(rgb) != row_pitch * h:
            raise ValueError("incomplete screen surface")
        rgb = b"".join(rgb[y * row_pitch : y * row_pitch + row_bytes] for y in range(h))
        screen.write_bytes(f"P6\n{w} {h}\n255\n".encode() + rgb)
    # Compare the captured screen with independently decoded guest scanout.
    # A small discrepancy can come from cursor overlay or display refresh.
    fb = i2c.qtest(io, f"readl {pipe + 0x20:#x}")
    raw = work / "fb.raw"
    i2c.qmp(
        control,
        "human-monitor-command",
        **{"command-line": f'pmemsave {fb:#x} {pitch * h:#x} "{raw}"'},
    )
    surface = raw.read_bytes()
    if len(surface) != pitch * h:
        raise ValueError("incomplete framebuffer readback")
    matches = packed_matches = samples = 0
    for y in range(5, h, 11):
        for x in range(3, w, 13):
            offset = y * pitch + 4 * x
            packed = (y * w + x) * 4
            dest = (y * w + x) * 3
            pixel = rgb[dest : dest + 3]
            samples += 1
            matches += pixel == surface[offset : offset + 3][::-1]
            packed_matches += pixel == surface[packed : packed + 3][::-1]
    capture = "qemu"
    if matches < samples * 0.97:
        # ls_fb.c draws non-256-byte-aligned visible rows as tightly packed,
        # even when the DC stride and the EFI framebuffer both include padding.
        # Require positive evidence of that exact model behavior.
        if pitch == w * 4 or packed_matches < samples * 0.97:
            raise ValueError(
                f"unexplained scanout mismatch: {matches}, {packed_matches} of {samples}"
            )
        screen.rename(output / "qemu-packed.ppm")
        capture = "DC framebuffer decoded using the programmed pitch"
        decoded = bytearray(row_bytes * h)
        for y in range(h):
            line = surface[y * pitch : y * pitch + w * 4]
            start = y * row_bytes
            for channel in range(3):
                decoded[start + channel : start + row_bytes : 3] = line[
                    2 - channel :: 4
                ]
        screen.write_bytes(f"P6\n{w} {h}\n255\n".encode() + decoded)
    return {
        "capture": capture,
        "hmp_vs_dc": [matches, samples],
        "hmp_vs_packed": [packed_matches, samples],
    }


def capture_pages(control, io, trace, proc, work, output, w, h, pitch, pipe):
    """Drive the setup pages by USB keyboard and capture complete guest surfaces."""
    from PIL import Image

    def send(command):
        i2c.qmp(control, "human-monitor-command", **{"command-line": command})

    pages = {}
    # Use the board's own stride: on some monitors the final scanline has padding.
    def capture(name, keys, delay=0.68):
        for key in keys.split():
            send("sendkey " + key)
            time.sleep(0.6)
        time.sleep(delay)
        if proc.poll() is not None or b"ASSERT [" in trace.read_bytes():
            raise RuntimeError(f"guest stopped while displaying {name}")
        i2c.qmp(control, "stop")
        fb = i2c.qtest(io, f"readl {pipe + 0x20:#x}")
        raw = work / "screen.raw"
        raw.unlink(missing_ok=True)
        send(f'pmemsave {fb:#x} {pitch * h:#x} "{raw}"')
        surface = raw.read_bytes()
        if len(surface) != pitch * h:
            raise ValueError("truncated display surface")
        picture = Image.frombytes("RGB", (w, h), surface, "raw", "BGRX", pitch, 1)
        # Ignore the header clock and the hint strip when detecting stuck pages.
        body = picture.crop((0, 48, w, h - 36)).tobytes()
        digest = hashlib.sha256(body).hexdigest()
        if digest in pages.values() or len(set(body)) < 10:
            raise ValueError(f"duplicate or blank {name} page")
        picture.save(output / (name + ".png"))
        pages[name] = digest
        i2c.qmp(control, "cont")

    i2c.qmp(control, "cont")
    capture("overview", "")
    capture("system", "up")
    capture("shortcuts", "down ret right")
    capture("firmware", "down left ret")
    capture("power", "left ret right ret")
    capture("performance", "left ret right ret")
    capture("platform", "left right")
    capture("catalog", "down ret")
    capture("catalog-list", "ret")
    capture("catalog-help", "ret")
    capture("quick", "esc esc esc down")
    capture("diagnostics", "down")
    capture("devices", "up up up ret up")
    capture("clock", "down ret", 4.0)
    capture("clock-options", "ret", 1.6)
    capture("clock-edit", "up ret", 1.5)
    capture("save-prompt", "f10", 1.2)
    capture("save-review", "y", 2.3)
    capture("save-confirm", "tab")
    # Save into the temporary SPI copy, then return to the app.
    send("sendkey ret")
    time.sleep(1.4)
    send("sendkey esc")
    time.sleep(1.5)
    capture("boot", "left right ret down")
    capture("boot-next", "n")
    capture("security", "c left right")
    capture("exit", "right")
    capture("languages", "ret up ret")
    capture("preferences", "esc esc left left left up")
    capture("preferences-last", "ret up")
    capture("theme", "down ret")
    capture("profile-edit", "esc down down down ret")
    capture("maintenance", "esc esc right ret down down ret", 4.0)
    return pages


def run(args):
    output = args.output
    output.mkdir(parents=True, exist_ok=False)
    trace = output / "uart.log"
    case = args.case
    timing, count = {
        "vga": (VGA, 1),
        "small": (SVGA, 2),
        "wide": (WXGA, 2),
        "1080p": (FULL_HD, 2),
        "cta": (HD, 2),
    }.get(case, (RECOVERY, 1))
    clk, w, hs, he, ht, h, vs, ve, vt, flags = timing
    payload = edid(case)
    (output / "edid.bin").write_bytes(payload)
    with tempfile.TemporaryDirectory() as tmp, ExitStack() as stack:
        work = Path(tmp)
        image = args.firmware.read_bytes()
        (work / "spi").write_bytes(image.ljust(16 << 20, b"\xff"))
        cmd = [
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
            f"file:{trace}",
            "-monitor",
            "none",
            "-qmp",
            "unix:qmp,server,nowait",
            "-qtest",
            "unix:io,server,nowait",
            "-qtest-log",
            "/dev/null",
            "-S",
            "-gdb",
            "unix:cpu,server,nowait",
            "-device",
            "usb-kbd,bus=usb-bus.2",
            "-drive",
            "if=pflash,format=raw,file=spi",
        ]
        if args.probe_media or args.setup_media:
            cmd += [
                "-drive",
                f"if=none,format=raw,readonly=on,id=probe,file={args.probe_media or args.setup_media}",
                "-device",
                "usb-storage,drive=probe,bus=usb-bus.2",
            ]
        proc = subprocess.Popen(
            cmd, cwd=work, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL
        )
        stack.callback(i2c.stop, proc)
        streams = []
        for name in ("qmp", "io"):
            sock = stack.enter_context(i2c.connect(work / name, proc))
            streams.append(stack.enter_context(sock.makefile("rwb", buffering=0)))
        control, io = streams
        json.loads(control.readline())
        i2c.qmp(control, "qmp_capabilities")
        bus = i2c.I2cBus(io, i2c.I2C_BASES[args.bus])
        i2c.attach_registers(control, bus)
        if case != "no-monitor":
            i2c.attach_registers(control, bus, 0x50, 0x24)
        for reg, value in {
            0x1B: 0xB0,
            0x1C: 9,
            0x1D: 1,
            0x1E: 0xA3,
            0x1A: 0x59,
        }.items():
            bus.register(reg, value)
        debug = Debug(work / "cpu")
        stack.callback(debug.leave)
        monitor = Monitor(debug, bus, payload)
        monitor.serve()
        if monitor.read_lengths != (
            [] if case == "no-monitor" else [128] * (len(payload) // 128)
        ):
            raise ValueError(f"incomplete EDID transactions {monitor.read_lengths}")
        if monitor.events[:3] != ["CTRL=5d", "CTRL=5f", "CTRL=59"] or monitor.granted:
            raise ValueError(f"unexpected DDC handshake {monitor.events}")
        expected_tpi = dict(
            enumerate(
                (
                    round(clk / 10) & 255,
                    round(clk / 10) >> 8,
                    round(clk * 1000 / (ht * vt)),
                    0,
                    ht & 255,
                    ht >> 8,
                    vt & 255,
                    vt >> 8,
                    0x60,
                    0,
                    0,
                )
            )
        )
        # The PLL need only approximate the requested pixel clock. Check its
        # actual programmed rate independently using the TPI word.
        actual_clock = monitor.video[0] | monitor.video[1] << 8
        if abs(actual_clock * 10 - clk) > clk // 200:
            raise ValueError(f"unexpected TPI pixel clock {actual_clock * 10} kHz")
        if any(monitor.video.get(k) != v for k, v in expected_tpi.items() if k >= 2):
            raise ValueError(f"unexpected TPI registers {monitor.video}")
        if bus.register(0x1A) != 0x40 or bus.register(0x1E) != 0xA0:
            raise ValueError("TPI power, output or unrelated control bits differ")

        # ConfigPipe has already programmed the DC when the transmitter timing
        # latch commits. Read the enumerated PCI BAR rather than a debug message.
        bar = i2c.qtest(io, "readl 0xfe00003010") & ~15
        pipe = bar + 0x1240 + args.bus * 16
        pitch = (w * 4 + 255) & ~255
        expected_dc = {
            0: 0x00100104,
            0x40: pitch,
            0x1C0: ht << 16 | w,
            0x240: vt << 16 | h,
            0x1E0: (0x40000000 if flags & 2 else 0xC0000000) | he << 16 | hs,
            0x260: (0x40000000 if flags & 4 else 0xC0000000) | ve << 16 | vs,
        }
        actual_dc = {
            reg: i2c.qtest(io, f"readl {pipe + reg:#x}") for reg in expected_dc
        }
        if actual_dc != expected_dc:
            raise ValueError(f"DC readback expected {expected_dc}, got {actual_dc}")
        sensor = i2c.qtest(io, "readq 0x1fe01510")
        if args.thermal_sample is not None:
            sensor = args.thermal_sample
            sensor_read(debug, sensor)
        i2c.qmp(control, "cont")
        if args.probe_media:
            marker = f"GOPTEST PASS modes={count} restored={w}x{h} Success".encode()
            data = wait_for(trace, marker, proc)
            if marker not in data or data.count(b"edge pixel OK") != count:
                raise ValueError(f"USB GOP protocol check failed in {trace}")
            degrees = ((sensor >> 32) & 255) - 100
            reading = (
                f"{degrees} C"
                if not sensor & 16 and -40 <= degrees <= 125
                else "unavailable"
            )
            if f"GOPTEST thermal {reading}".encode() not in data:
                raise ValueError(
                    f"temperature provider disagreed with sample {sensor:#x}"
                )
            capture_result = {
                "thermal_sample": hex(sensor),
                "thermal_source": "simulated ADC response"
                if args.thermal_sample is not None
                else "vendor MMIO",
                "thermal_display": reading,
                "probe_media_sha256": hashlib.sha256(
                    args.probe_media.read_bytes()
                ).hexdigest(),
            }
            phase = "USB GOP consumer"
        else:
            data = wait_for(trace, b"[Bds]BdsWait", proc)
            if (
                f"GraphicsConsole video resolution {w} x {h}".encode() not in data
                or f"GOP ready ({w}x{h}-32)".encode() not in data
                or f"modes {count}\r".encode() not in data
            ):
                raise ValueError(f"unexpected console or GOP mode in {trace}")
            capture_result = capture_setup(
                control, io, trace, proc, work, output, w, h, pitch, pipe, expected_dc
            )
            phase = "F3"
            if args.setup_media:
                capture_result["pages"] = capture_pages(
                    control, io, trace, proc, work, output, w, h, pitch, pipe
                )
                phase = "setup pages"
        result = {
            "firmware_sha256": hashlib.sha256(image).hexdigest(),
            "case": case,
            "size": [w, h],
            "modes": count,
            "pitch": pitch,
            "bus": args.bus,
            **capture_result,
            "edid_block_reads": monitor.read_lengths,
            "control": monitor.events,
            "tpi": monitor.video,
            "dc": actual_dc,
        }
        (output / "readback.json").write_text(json.dumps(result, indent=2) + "\n")
        print(
            f"PASS {case} I2C{args.bus}: {w}x{h}, pitch {pitch}, {count} GOP mode(s), {phase}",
            flush=True,
        )


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for option in ("qemu", "firmware", "output"):
        parser.add_argument(
            "--" + option, type=lambda v: Path(v).resolve(), required=True
        )
    parser.add_argument(
        "--case",
        choices=(
            "vga",
            "small",
            "wide",
            "1080p",
            "cta",
            "bad-cta",
            "checksum",
            "overclock",
            "interlaced",
            "invalid-sync",
            "no-monitor",
        ),
        required=True,
    )
    media = parser.add_mutually_exclusive_group()
    media.add_argument(
        "--setup-media",
        type=lambda v: Path(v).resolve(),
        help="attach the Buildroot USB disk and capture the Chinese setup pages",
    )
    media.add_argument(
        "--probe-media",
        type=lambda v: Path(v).resolve(),
        help="FAT USB disk with GopCheck as the removable-media application",
    )
    parser.add_argument("--bus", type=int, choices=(0, 1), default=0)
    parser.add_argument(
        "--thermal-sample",
        type=lambda v: int(v, 0),
        help="model a single raw ADC result for the USB test",
    )
    args = parser.parse_args()
    if args.thermal_sample is not None and (
        not args.probe_media or not 0 <= args.thermal_sample < 1 << 64
    ):
        parser.error(
            "--thermal-sample requires --probe-media and a 64-bit unsigned value"
        )
    run(args)
