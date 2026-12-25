#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Ko_KO_CHICKEN
#
# build_android_tools.sh - builds the three static arm64 programs that the scripts in this folder push to the phone:
#   klimt_gpt, klimt_f2fs_resize   from the .c files next to this script
#   klimt_sgdisk                   GPT fdisk 1.0.10 (GPL-2.0), used read-only as a second opinion on the GPT
#
# Ubuntu 24.04:  sudo apt install gcc-aarch64-linux-gnu g++-aarch64-linux-gnu make curl xz-utils uuid-dev
# Run:           bash build_android_tools.sh
set -euo pipefail
cd "$(dirname "$0")"
HERE=$PWD
CC=aarch64-linux-gnu-gcc
CXX=aarch64-linux-gnu-g++

# One R+X segment, no .bss: kernel 6.6 on the phone fails to load a static ELF whose .bss-only segment is not page aligned.
F="-O2 -static -nostdlib -ffreestanding -fno-stack-protector -Wl,-z,noseparate-code -Wl,--build-id=none -Wl,-z,max-page-size=4096"
$CC $F -o klimt_gpt klimt_gpt_v0_2.c
$CC $F -o klimt_f2fs_resize klimt_f2fs_resize_v0_5.c

W=$(mktemp -d)
trap 'rm -rf "$W"' EXIT
fetch() {   # url sha256
    curl -fsSL -o "$W/${1##*/}" "$1"
    echo "$2  $W/${1##*/}" | sha256sum -c --quiet
    tar -C "$W" -xf "$W/${1##*/}"
}
U=http://archive.ubuntu.com/ubuntu/pool
fetch "$U/main/p/popt/popt_1.19+dfsg.orig.tar.xz" 4cd0cd2963d0c4078f65949599d97135c15ee6c09cf3a36a9a1b2753025bb06b
fetch "$U/main/g/gdisk/gdisk_1.0.10.orig.tar.gz" 2abed61bc6d2b9ec498973c0440b8b804b7a72d7144069b5a9209b2ad693a282

( cd "$W/popt-1.19" && ./configure --host=aarch64-linux-gnu --enable-static --disable-shared --disable-nls >/dev/null && make -s -C src >/dev/null )
mkdir -p "$W/inc/uuid"
cp /usr/include/uuid/uuid.h "$W/inc/uuid/"                    # header only; uuid_stub.c replaces libuuid
cd "$W/gptfdisk-1.0.10"
$CC -O2 -I"$W/inc" -c -o uuid_stub.o "$HERE/uuid_stub.c"
$CXX -O2 -static -Wno-write-strings -I"$W/inc" -I"$W/popt-1.19/src" -o "$HERE/klimt_sgdisk" \
    crc32.cc support.cc guid.cc gptpart.cc mbrpart.cc basicmbr.cc mbr.cc gpt.cc bsd.cc parttypes.cc attributes.cc \
    diskio.cc diskio-unix.cc sgdisk.cc gptcl.cc uuid_stub.o "$W/popt-1.19/src/.libs/libpopt.a"
cd "$HERE"
aarch64-linux-gnu-strip klimt_sgdisk
chmod 755 klimt_gpt klimt_f2fs_resize klimt_sgdisk
ls -l klimt_gpt klimt_f2fs_resize klimt_sgdisk
echo "OK"
