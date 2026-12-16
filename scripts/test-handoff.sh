#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause-Patent
# Usage: sh scripts/test-handoff.sh EDK2_ROOT ls2k1000-la.dtb
set -eu
root=$(CDPATH='' cd -- "$(dirname "$0")/.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
for opt in -O0 -O2; do
  "${CC:-cc}" -std=c11 -Wall -Werror -fshort-wchar -DMDEPKG_NDEBUG "$opt" \
    -I"$1/MdePkg/Include" -I"$1/MdePkg/Include/LoongArch64" \
    -I"$root/Platform/Loongson/Loongson2K1000Pkg/Library/PlatformBootManagerLib" \
    "$root/scripts/test-handoff.c" -lfdt -o "$tmp/handoff"
  "$tmp/handoff" "$2"
done
