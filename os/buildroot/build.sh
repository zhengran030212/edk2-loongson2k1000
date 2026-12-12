#!/usr/bin/env bash
# Build the scalar Buildroot userspace, EFI-stub kernel and removable GPT disk.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
work=$(realpath -m "${1:?usage: build.sh OUTPUT_DIRECTORY}")
cache=${OS_DOWNLOADS:-"$work/downloads"}
jobs=${JOBS:-$(nproc)}
mkdir -p "$work/src" "$cache" "$work/kernel"
cache=$(cd "$cache" && pwd)
scratch=$(mktemp -d "$work/src/.stage.XXXXXX")
trap 'rm -rf "$scratch"' EXIT

fetch() {
    local name=$1 sha=$2 url=$3
    if [[ ! -f "$cache/$name" ]]; then
        curl -fL --retry 3 "$url/$name" -o "$scratch/$name"
        (cd "$scratch" && echo "$sha  $name" | sha256sum -c -)
        mv "$scratch/$name" "$cache/$name"
    fi
    (cd "$cache" && echo "$sha  $name" | sha256sum -c -)
}
br=buildroot-2025.08.1
linux=linux-6.12.62
fetch "$br.tar.xz" cf9152c21bde15ec87539eb3c1a8653b7ab41c0042cfabf1f81fd178e8a5ffd7 \
    "${BUILDROOT_MIRROR:-https://buildroot.org/downloads}"
fetch "$linux.tar.xz" 13e2c685ac8fab5dd992dd105732554dae514aef350c2a8c7418e7b74eb62c13 \
    "${KERNEL_MIRROR:-https://cdn.kernel.org/pub/linux/kernel/v6.x}"
if [[ ! -d "$work/src/$br" ]]; then
    tar xf "$cache/$br.tar.xz" -C "$scratch"
    mv "$scratch/$br" "$work/src/$br"
fi
patch_id=$(sha256sum "$here/linux-ls2k-qemu.patch" | cut -c1-12)
k="$work/src/$linux-$patch_id"
if [[ ! -d "$k" ]]; then
    tar xf "$cache/$linux.tar.xz" -C "$scratch"
    patch --batch -d "$scratch/$linux" -p1 < "$here/linux-ls2k-qemu.patch"
    mv "$scratch/$linux" "$k"
fi

brmake=(make -C "$work/src/$br" "O=$work/buildroot")
"${brmake[@]}" "BR2_DEFCONFIG=$here/ls2k_defconfig" defconfig
# GNU m4 1.4.20's gnulib declarations predate glibc 2.43's generic macros.
if printf '#include <features.h>\n#if !__GLIBC_PREREQ(2,43)\n#error older libc\n#endif\n' |
        "${HOSTCC:-cc}" -E -x c - >/dev/null 2>&1; then
    HOST_CFLAGS="-O2 -include $here/host-m4-glibc.h" "${brmake[@]}" -j"$jobs" host-m4
fi
"${brmake[@]}" -j"$jobs"
export ARCH=loongarch CROSS_COMPILE=${CROSS_COMPILE:-loongarch64-unknown-linux-gnu-}
ld=${KERNEL_LD:-loongarch64-linux-gnu-ld}
kernel_make=(make -C "$k" "O=$work/kernel" "LD=$ld")
cp "$here/linux_defconfig" "$work/kernel/.config"
"$k/scripts/config" --file "$work/kernel/.config" --set-str INITRAMFS_SOURCE \
    "$work/buildroot/images/rootfs.cpio.gz"
"${kernel_make[@]}" olddefconfig
"${kernel_make[@]}" -j"$jobs" vmlinux.efi
"$here/make-esp.sh" "$work/kernel/arch/loongarch/boot/vmlinux.efi" "$work/ls2k-buildroot.img"
sha256sum "$work/buildroot/images/rootfs.cpio.gz" "$work/ls2k-buildroot.img"
