#!/usr/bin/env bash
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
work=$(realpath -m "${1:?usage: build-fixture.sh NEW_DIRECTORY}")
revision=56ee772cd2a26de6b6f96afc74f5084a8b9b45fe
mkdir -p "$(dirname "$work")"
mkdir "$work"
git init -q "$work/src"
git -C "$work/src" fetch -q --depth=1 "${QEMU_SOURCE:-https://github.com/foxsen/qemu-up.git}" "$revision"
git -C "$work/src" checkout -q --detach FETCH_HEAD
test "$(git -C "$work/src" rev-parse HEAD)" = "$revision"
git -C "$work/src" apply --unidiff-zero "$here/qemu.patch"
cp "$here/edu-fixture.c" "$work/src/hw/loongarch/edu-fixture.c"
mkdir "$work/build"
cd "$work/build"
"$work/src/configure" --target-list=loongarch64-softmmu --disable-werror --disable-docs \
    --disable-gtk --disable-sdl --disable-vnc --disable-tools --disable-guest-agent \
    --disable-plugins --disable-opengl --disable-slirp --disable-gnutls --disable-curl --disable-capstone
ninja -j"${JOBS:-$(nproc)}" qemu-system-loongarch64
./qemu-system-loongarch64 -M help | grep -F edu-fixture
