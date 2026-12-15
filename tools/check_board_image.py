#!/usr/bin/env python3
"""Check the default W25Q32 board image, including the reset entry and DXE core."""

import argparse
import lzma
from pathlib import Path
import struct
import uuid


def require(condition, message):
    if not condition:
        raise ValueError(message)


def guid(text):
    return uuid.UUID(text).bytes_le


def little(data):
    return int.from_bytes(data, "little")


def files(volume):
    require(len(volume) >= 56 and volume[40:44] == b"_FVH", "invalid FV signature")
    size, = struct.unpack_from("<Q", volume, 32)
    hdr, = struct.unpack_from("<H", volume, 48)
    require(size == len(volume), f"FV size {size:#x} does not match region {len(volume):#x}")
    require(56 <= hdr <= size and hdr % 2 == 0, "invalid FV header length")
    require(sum(struct.unpack_from(f"<{hdr // 2}H", volume)) % 65536 == 0,
            "invalid FV header checksum")
    pos = (hdr + 7) & ~7
    while pos + 24 <= size and volume[pos:pos + 24] != b"\xff" * 24:
        header = volume[pos:pos + 24]
        length = little(header[20:23])
        data = pos + 24
        if header[19] & 1:  # FFS_ATTRIB_LARGE_FILE
            require(length == 0 and data + 8 <= size, "invalid extended FFS header")
            length = little(volume[data:data + 8])
            data += 8
        end = pos + length
        require(data <= end <= size, f"FFS at {pos:#x} exceeds FV")
        yield header[:16], header[18], data, end
        pos = (end + 7) & ~7


def sections(image, start, end):
    while start < end:
        require(start + 4 <= end, "incomplete section header")
        length = little(image[start:start + 3])
        data = start + 4
        if length == 0xffffff:
            require(data + 4 <= end, "incomplete extended section header")
            length = little(image[data:data + 4])
            data += 4
        following = start + length
        require(data <= following <= end, f"invalid section size at {start:#x}")
        yield image[start + 3], start, data, following
        start = (following + 3) & ~3


def has_loongarch64_dxe_core(volume):
    for _, kind, data, end in files(volume):
        if kind != 5:  # EFI_FV_FILETYPE_DXE_CORE
            continue
        for section_type, _, body, limit in sections(volume, data, end):
            if section_type != 0x10:  # EFI_SECTION_PE32
                continue
            pe = volume[body:limit]
            require(len(pe) >= 64 and pe[:2] == b"MZ", "invalid DXE core DOS header")
            offset = little(pe[0x3c:0x40])
            require(64 <= offset <= len(pe) - 26 and pe[offset:offset + 4] == b"PE\0\0",
                    "invalid DXE core PE signature")
            machine = little(pe[offset + 4:offset + 6])
            optional_size = little(pe[offset + 20:offset + 22])
            require(2 <= optional_size <= len(pe) - offset - 24, "invalid DXE optional header")
            magic = little(pe[offset + 24:offset + 26])
            require(machine == 0x6264 and magic == 0x20b, "DXE core must be LoongArch64 PE32+")
            return True
        raise ValueError("missing executable section in DXE core")
    return False


def check(image):
    require(len(image) == 0x360000, "expected the full 0x360000-byte board firmware")
    reset = image[:0x100000]
    op = little(reset[:4])
    require(op >> 26 == 0x14, "no LoongArch B instruction at reset")
    imm = ((op & 0x3ff) << 16) | ((op >> 10) & 0xffff)
    target = (imm - (1 << 26) if imm & (1 << 25) else imm) * 4
    entries = list(files(reset))
    require(any(name == guid("a2271c48-50ea-4b71-9247-299ef2ee849f") and kind == 6
                for name, kind, _, _ in entries), "missing SPI PEIM in the reset window")
    te_entries = []
    for _, kind, data, end in entries:
        if kind == 3:  # EFI_FV_FILETYPE_SECURITY_CORE
            for stype, _, body, limit in sections(reset, data, end):
                if stype == 0x12 and body + 40 <= limit and reset[body:body + 4] == b"VZd\x62":
                    stripped, entry = struct.unpack_from("<HI", reset, body + 6)
                    addr = body + 40 - stripped + entry
                    require(body <= addr < limit, "SEC entry outside its TE section")
                    te_entries.append(addr)
    require(te_entries == [target], f"reset branch {target:#x} misses SEC entry {te_entries}")
    # DA=1, PG=0, DATF=CC and DATM=SUC for real XIP and uncached MMIO.
    entry_code = reset[target:target + 0x400]
    for sequence in ("0ca080032c000004", "0da080032d000004"):
        require(bytes.fromhex(sequence) in entry_code,
                "SEC must keep CRMD=0x28 before and after DDR")
    require(bytes.fromhex("1220001408008403") in reset[target:target + 0x10000],
            "cold DRAM_INIT poll budget missing")

    store = image[0x100000:]
    for _, kind, data, end in files(store):
        if kind != 0x0b:  # EFI_FV_FILETYPE_FIRMWARE_VOLUME_IMAGE
            continue
        for stype, start, body, limit in sections(store, data, end):
            if stype != 2 or store[body:body + 16] != guid("ee4e5898-3914-4259-9d6e-dc7bd79403cf"):
                continue
            require(body + 20 <= limit, "short LZMA guided section")
            payload = start + little(store[body + 16:body + 18])
            require(body + 20 <= payload < limit, "invalid LZMA data offset")
            decoder = lzma.LZMADecompressor(format=lzma.FORMAT_ALONE, memlimit=128 << 20)
            nested = decoder.decompress(store[payload:limit], max_length=64 << 20)
            require(decoder.eof and not decoder.unused_data, "incomplete or oversized DXE stream")
            for inner, _, beginning, finish in sections(nested, 0, len(nested)):
                if inner == 0x17 and has_loongarch64_dxe_core(nested[beginning:finish]):
                    return (f"reset -> LoongArch64 SEC at {target:#x}; SPI PEIM within 1 MiB; "
                            f"LoongArch64 PE32+ DXE core in {limit - payload:,}-byte LZMA stream at {0x100000 + payload:#x}")
    raise ValueError("missing DXE core in the SPI firmware volume")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("firmware", type=Path)
    args = parser.parse_args()
    try:
        print(check(args.firmware.read_bytes()))
    except (OSError, ValueError, struct.error, lzma.LZMAError) as exc:
        parser.exit(1, f"{args.firmware}: {exc}\n")
