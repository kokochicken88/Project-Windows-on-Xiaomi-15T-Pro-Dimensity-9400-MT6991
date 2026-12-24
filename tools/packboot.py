#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Ko_KO_CHICKEN
"""
packboot.py — 零依賴的 Android boot image v4 打包器

Ubuntu 的 mkbootimg 套件缺 gki 子模組會直接爆掉,而 v4 的格式其實很單純:
  page 0     : 1584 bytes 標頭,補 0 到 4096
  page 1..   : kernel,補 0 到頁邊界
  (ramdisk 可選,本工具留空)

v3/v4 的 page size 固定 4096,而且標頭裡**沒有載入位址欄位**
—— 那是 LK 寫死的。

用法:
  python3 packboot.py KLIMT_UEFI.fd.lz4 klimt-<tag>-boot.img
"""

import struct
import sys

PAGE = 4096
MAGIC = b"ANDROID!"
CMDLINE_SIZE = 1536          # BOOT_ARGS_SIZE 512 + BOOT_EXTRA_ARGS_SIZE 1024
HDR_SIZE = 1584              # v4 標頭實際長度


def pad(b: bytes, page: int = PAGE) -> bytes:
    rem = len(b) % page
    return b if rem == 0 else b + b"\0" * (page - rem)


def build(kernel: bytes, cmdline: str = "") -> bytes:
    cl = cmdline.encode()
    if len(cl) >= CMDLINE_SIZE:
        raise SystemExit("cmdline 太長(上限 %d)" % (CMDLINE_SIZE - 1))

    hdr = MAGIC
    hdr += struct.pack("<I", len(kernel))     # kernel_size
    hdr += struct.pack("<I", 0)               # ramdisk_size
    hdr += struct.pack("<I", 0)               # os_version
    hdr += struct.pack("<I", HDR_SIZE)        # header_size
    hdr += b"\0" * 16                         # reserved[4]
    hdr += struct.pack("<I", 4)               # header_version
    hdr += cl.ljust(CMDLINE_SIZE, b"\0")      # cmdline
    hdr += struct.pack("<I", 0)               # signature_size (v4)

    assert len(hdr) == HDR_SIZE, len(hdr)
    return pad(hdr) + pad(kernel)


def main():
    if len(sys.argv) < 3:
        print(__doc__)
        return 1

    with open(sys.argv[1], "rb") as f:
        kernel = f.read()

    if not kernel:
        raise SystemExit("kernel 檔是空的,先檢查 objcopy 有沒有成功")

    img = build(kernel, sys.argv[3] if len(sys.argv) > 3 else "")

    with open(sys.argv[2], "wb") as f:
        f.write(img)

    print("kernel  %d bytes" % len(kernel))
    print("boot    %d bytes -> %s" % (len(img), sys.argv[2]))

    if len(kernel) < 256:
        print("!! kernel 小於 256 bytes,建置大概出問題了,先別刷")
    elif len(img) > 64 << 20:
        print("!! 映像超過 64 MB,放不進 boot 分割區")
    return 0


if __name__ == "__main__":
    sys.exit(main())
