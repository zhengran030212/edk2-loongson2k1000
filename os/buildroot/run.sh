#!/usr/bin/env bash
# Launch an interactive Education Pi on a disposable copy of the SPI flash.
set -euo pipefail
fw=$(realpath "${1:?usage: run.sh UEFI.fd ls2k-buildroot.img}")
disk=$(realpath "${2:?missing EFI disk image}")
qemu=$(command -v "${LS2K_QEMU:-qemu-system-loongarch64}")
qemu=$(realpath "$qemu")
test -s "$disk"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cd "$tmp"
python3 - "$fw" <<'PY'
from pathlib import Path
import sys

program = Path(sys.argv[1]).read_bytes()
if len(program) != 0x360000:
    raise SystemExit("expected the full LS2K1000LA board firmware")
Path("spi.bin").write_bytes(program + b"\xff" * (16 * 1024 * 1024 - len(program)))
PY
ln -s "$disk" os.img
display=(-display none)
if [[ -n "${VNC_DISPLAY:-}" ]]; then
    display=(-vnc "$VNC_DISPLAY" -device usb-kbd,bus=usb-bus.2 -device usb-tablet,bus=usb-bus.2)
fi
"$qemu" -M ls2k -m 2048 -smp 2 "${display[@]}" -serial mon:stdio -net none \
    -drive if=pflash,format=raw,file=spi.bin -drive if=none,id=os,format=raw,file=os.img,snapshot=on \
    -device usb-storage,drive=os,bus=usb-bus.2
