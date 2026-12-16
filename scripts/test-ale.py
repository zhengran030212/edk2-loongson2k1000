#!/usr/bin/env python3
"""Run on the host with the pinned edk2 include tree and optional raw EJTAG snapshots."""
from pathlib import Path
import os, subprocess, sys, tempfile

root = Path(__file__).resolve().parents[1]
sdk = Path(sys.argv[1]).resolve()
lib = root / 'Platform/Loongson/Loongson2K1000Pkg/Library/LoongsonAlignmentLib'
flags = ['-std=c11', '-Wall', '-Werror', '-fshort-wchar', '-DMDEPKG_NDEBUG',
         '-D_PCD_VALUE_PcdFlashNvStorageVariableBase64=0xef70000ULL',
         '-I' + str(lib), '-I' + str(sdk / 'MdePkg/Include'), '-I' + str(sdk / 'MdePkg/Include/LoongArch64'),
         '-I' + str(sdk / 'MdeModulePkg/Include')]
with tempfile.TemporaryDirectory() as d:
    app = Path(d) / 'replay'
    for opt in ('-O0', '-O2'):
        subprocess.run([os.getenv('CC','cc'), *flags, opt, str(root/'scripts/test-ale.c'), '-o', app], check=True)
        subprocess.run([app, *sys.argv[2:]], check=True)
