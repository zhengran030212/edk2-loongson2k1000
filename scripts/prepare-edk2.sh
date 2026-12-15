#!/usr/bin/env bash
# Stage the board overlay in a dedicated checkout of the pinned EDK II tree.
set -euo pipefail
port=$(cd "$(dirname "$0")/.." && pwd)
edk=$(cd "${1:?usage: prepare-edk2.sh EDK2_DIRECTORY}" && pwd)
pkg=Platform/Loongson/Loongson2K1000Pkg
test -f "$edk/edksetup.sh"
git -C "$port" submodule update --init --depth 1 -- ModernSetupPkg
git -C "$port/ModernSetupPkg" submodule update --init --depth 1 -- External/lvgl
PYTHONDONTWRITEBYTECODE=1 python3 "$port/tools/prepare_modern_setup.py" "$edk"
mkdir -p "$edk/$pkg"
cp -a "$port/$pkg/." "$edk/$pkg/"
cp "$port/assets/logo.bmp" "$edk/MdeModulePkg/Logo/Logo.bmp"
cp -a "$port/assets/hii-zh/." "$edk/"

# Build the board-specific refill handler against precisely the same page
# table implementation as the upstream CPU drivers. Keep virt on its own INF.
mmu=Library/LoongsonCpuMmuLib
upstream="$edk/UefiCpuPkg/Library/CpuMmuLib/LoongArch64"
for file in Page.h TlbExceptionHandle.h TlbInvalid.h TlbInvalid.S; do
  cp "$upstream/$file" "$edk/$pkg/$mmu/$file"
done
# The handler executes at the destination of the copy in the vector page.
sed 's/InvalidateInstructionCacheRange ((VOID \*)(UINTN)HandleTlbRefillStart, Length)/InvalidateInstructionCacheRange ((VOID *)TlbReEntry, Length)/' \
  "$upstream/CpuMmu.c" > "$edk/$pkg/$mmu/CpuMmu.c"

ddr=Sec/PreMem/DdrEntry.S
python3 "$port/tools/merge_asm_includes.py" "$port/$pkg/$ddr" > "$edk/$pkg/$ddr"
dts="$edk/$pkg/Dts"
cpp -nostdinc -undef -D__DTS__ -x assembler-with-cpp -I "$dts/include" "$dts/ls2k1000-la.dts" |
  dtc -q -I dts -O dtb -o "$dts/ls2k1000-la.dtb" -
python3 "$port/tools/prepare_loongarch_alignment.py" "$edk"
python3 "$port/tools/patch_qemu_target.py" "$edk"
