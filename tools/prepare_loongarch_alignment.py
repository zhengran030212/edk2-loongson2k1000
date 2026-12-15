#!/usr/bin/env python3
"""Align the copied LoongArch vector in the dedicated pinned EDK II checkout."""
from pathlib import Path
import sys

VECTOR = Path("UefiCpuPkg/Library/CpuExceptionHandlerLib/LoongArch/LoongArch64/ExceptionHandlerAsm.S")


def align_vector(source):
    # The source can already run at an aligned address while the copied
    # .dword is misaligned. Both labels must have the same alignment.
    newline = b"\r\n" if b"\r\n" in source else b"\n"
    for label in (b"ASM_PFX(ExceptionEntryStart):", b"ExceptionEntryAddress:"):
        anchor = newline + label + newline
        if source.count(anchor) != 1:
            raise ValueError(f"unexpected LoongArch exception source at {label!r}")
        aligned = newline + b"  .balign 8" + anchor
        if aligned not in source:
            source = source.replace(anchor, aligned)
    return source


if __name__ == "__main__":
    path = Path(sys.argv[1]) / VECTOR
    before = path.read_bytes()
    after = align_vector(before)
    if after != before:
        path.write_bytes(after)
