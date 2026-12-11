#!/usr/bin/env bash
# Package a LoongArch EFI-stub kernel with a built-in initramfs as removable media.
set -euo pipefail
kernel=$(realpath "${1:?usage: make-esp.sh vmlinux.efi output.img}")
out=${2:?missing output disk image}
test -s "$kernel"
parent=$(dirname "$out")
tmp=$(mktemp -d "$parent/.ls2k-esp.XXXXXX")
trap 'rm -rf "$tmp"' EXIT
mib=$(( ($(stat -c %s "$kernel") + 1048575) / 1048576 + 24 ))
(( mib >= 72 )) || mib=72
truncate -s "${mib}M" "$tmp/efi.fat"
mkfs.vfat --invariant -F 32 -n LS2KBOOT "$tmp/efi.fat" >/dev/null
mmd -i "$tmp/efi.fat" ::/EFI ::/EFI/BOOT
mcopy -i "$tmp/efi.fat" "$kernel" ::/EFI/BOOT/BOOTLOONGARCH64.EFI
truncate -s "$((mib + 2))M" "$tmp/disk.img"
sgdisk -og -n "1:2048:+${mib}M" -t 1:ef00 -c 1:"Loongson EFI" "$tmp/disk.img" >/dev/null
dd if="$tmp/efi.fat" of="$tmp/disk.img" bs=1M seek=1 conv=notrunc status=none
mv -T "$tmp/disk.img" "$out"
