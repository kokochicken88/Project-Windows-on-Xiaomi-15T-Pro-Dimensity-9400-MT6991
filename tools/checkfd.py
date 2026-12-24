#!/usr/bin/env python3
# -*- coding: utf-8 -*-
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Ko_KO_CHICKEN
"""
checkfd.py -- 直接拆開 KLIMT_UEFI.fd 或 klimt-*-boot.img,確認這顆映像「實際上」是什麼。

用法:
    python3 checkfd.py KLIMT_UEFI.fd
    python3 checkfd.py klimt-<tag>-boot.img
    python3 checkfd.py klimt-<tag>-boot.img --all      # 列出全部模組

只用標準函式庫。刷機前跑一次,可以避免「以為在測 A 其實刷到 B」這種整輪白做的錯。
"""

import sys, struct, uuid, lzma, hashlib, re

# ---------- 已知 GUID ----------
PROTO = {
    "26baccb1-6f42-11d4-bce7-0080c73c8881": "gEfiCpuArch",
    "26baccb2-6f42-11d4-bce7-0080c73c8881": "gEfiMetronomeArch",
    "26baccb3-6f42-11d4-bce7-0080c73c8881": "gEfiTimerArch",
    "665e3ff6-46cc-11d4-9a38-0090273fc14d": "gEfiBdsArch",
    "665e3ff5-46cc-11d4-9a38-0090273fc14d": "gEfiWatchdogTimerArch",
    "b7dfb4e1-052f-449f-87be-9818fc91b733": "gEfiRuntimeArch",
    "1e5668e2-8481-11d4-bcf1-0080c73c8881": "gEfiVariableArch",
    "6441f818-6362-4e44-b570-7dba31dd2453": "gEfiVariableWriteArch",
    "5053697e-2cbc-4819-90d9-0580deee5754": "gEfiCapsuleArch",
    "1da97072-bddc-4b30-99f1-72a0b56fff2a": "gEfiMonotonicCounterArch",
    "27cfac88-46cc-11d4-9a38-0090273fc14d": "gEfiResetArch",
    "27cfac87-46cc-11d4-9a38-0090273fc14d": "gEfiRealTimeClockArch",
    "a46423e3-4617-49f1-b9ff-d1bfa9115839": "gEfiSecurityArch",
    "94ab2f58-1438-4ef1-9152-18941a3a0e68": "gEfiSecurity2Arch",
    "2890b3ea-053d-1643-ad0c-d64808da3ff1": "gHardwareInterrupt",
    "32898322-2da1-474a-baaa-f3f7cf569470": "gHardwareInterrupt2",
    "e11faca0-4710-4c8e-a7a2-01baa2591b4c": "gFdtClient",
    "13a3f0f6-264a-3ef0-f2e0-dec512342f34": "gEfiPcd",
    "0379be4e-d706-437d-b037-edb82fb772a4": "DevicePathUtilities",
    "d1a86e3f-0707-4c35-83cd-dc2c29c891a3": "NvVarStoreFormatted",
    "8f644fa9-e850-4db1-9ce2-0b44698e8da4": "gEfiFvBlock",
    "220e73b6-6bdb-4413-8405-b974b108619a": "gEfiFirmwareVolume2",
    "0fd96974-23aa-4cdc-b9cb-98d17750322a": "gEfiHiiString",
    "587e72d7-cc50-4f79-8209-ca291fc1a10f": "gEfiHiiConfigRouting",
    "ef9fc172-a1b2-4693-b327-6d32fc416042": "gEfiHiiDatabase",
    "b9d4c360-bcfb-4f9b-9298-53c136982258": "gEfiFormBrowser2",
    "3152bca5-eade-433d-862e-c01cdc291f44": "gEfiRng",
}
DEPEX_OP = {0: "BEFORE", 1: "AFTER", 2: "PUSH", 3: "AND", 4: "OR",
            5: "NOT", 6: "TRUE", 7: "FALSE", 8: "END", 9: "SOR"}
LZMA_GUID = "ee4e5898-3914-4259-9d6e-dc7bd79403cf"

# 監看的重點模組
WATCH = ("KlimtWdtDxe", "KlimtCkptDxe", "ArmGicDxe", "ArmTimerDxe", "ArmCpuDxe",
         "ResetSystemRuntimeDxe", "VirtioFdtDxe", "FdtClientDxe",
         "DevicePathDxe", "PcdDxe", "RngDxe")

# WDT base 0x1C01_0000 的 MOVZ/MOVK 立即數編碼
WDT_IMM = (0xD2A38020, 0xF2A38020)


def die(msg):
    print("ERROR: " + msg)
    sys.exit(1)


# ---------- FV / FFS 解析 ----------
def parse_fv(buf, fv_off):
    """回傳 [(guid, ffs_type, offset, size, body_bytes), ...]"""
    if buf[fv_off + 0x28:fv_off + 0x2C] != b"_FVH":
        die("offset 0x%x 不是 FV 標頭" % fv_off)
    fv_len = struct.unpack_from("<Q", buf, fv_off + 0x20)[0]
    hdr_len = struct.unpack_from("<H", buf, fv_off + 0x30)[0]
    ext_off = struct.unpack_from("<H", buf, fv_off + 0x34)[0]
    start = fv_off + hdr_len
    if ext_off:
        e = fv_off + ext_off
        ext_size = struct.unpack_from("<I", buf, e + 16)[0]
        start = (e + ext_size + 7) & ~7
    out, off, end = [], start, fv_off + fv_len
    while off + 24 <= end:
        if buf[off:off + 24] == b"\xff" * 24:      # 空白區,結束
            break
        ftype = buf[off + 0x12]
        attr = buf[off + 0x13]
        size = buf[off + 0x14] | (buf[off + 0x15] << 8) | (buf[off + 0x16] << 16)
        hdr = 24
        if attr & 0x01:                             # LARGE_FILE
            size = struct.unpack_from("<Q", buf, off + 0x18)[0]
            hdr = 32
        if size < hdr or off + size > end:
            break
        out.append((uuid.UUID(bytes_le=buf[off:off + 16]), ftype, off, size,
                    buf[off + hdr:off + size]))
        off = (off + size + 7) & ~7                 # FFS 之間 8-byte 對齊
    return out


def parse_sections(body):
    """回傳 [(sec_type, hdr_len, sec_bytes), ...]  -- section 之間是 4-byte 對齊"""
    out, off = [], 0
    while off + 4 <= len(body):
        size = body[off] | (body[off + 1] << 8) | (body[off + 2] << 16)
        stype = body[off + 3]
        hdr = 4
        if size == 0xFFFFFF:
            size = struct.unpack_from("<I", body, off + 4)[0]
            hdr = 8
        if size < hdr or off + size > len(body):
            break
        out.append((stype, hdr, body[off:off + size]))
        off = (off + size + 3) & ~3                 # 注意:是 4 不是 8
    return out


def decode_depex(b):
    out, i = [], 0
    while i < len(b):
        op = b[i]; i += 1
        if op == 2:
            g = str(uuid.UUID(bytes_le=b[i:i + 16])); i += 16
            out.append(PROTO.get(g, g))
        else:
            out.append(DEPEX_OP.get(op, hex(op)))
    return " ".join(out)


DLL_RE = re.compile(rb"[ -~]{10,300}\.dll")


def module_name(body, guid):
    m = DLL_RE.findall(body)
    return m[-1].decode().split("/")[-1][:-4] if m else str(guid)



def s_count(body, word):
    """計算 body 內對齊為 4 的位置上出現指定 32-bit 指令編碼的次數"""
    n = 0
    for i in range(0, max(0, len(body) - 4), 4):
        if struct.unpack_from("<I", body, i)[0] == word:
            n += 1
    return n

def count_wdt_imm(body):
    n = 0
    for i in range(0, max(0, len(body) - 4)):
        w = struct.unpack_from("<I", body, i)[0]
        if (w & 0xFFFFFFE0) in WDT_IMM:
            n += 1
    return n


# ---------- 主流程 ----------
def load_fd(path):
    raw = open(path, "rb").read()
    if raw[:8] == b"ANDROID!":
        ks = struct.unpack_from("<I", raw, 8)[0]
        rs = struct.unpack_from("<I", raw, 12)[0]
        hv = struct.unpack_from("<I", raw, 40)[0]
        print("[boot.img] size=%d  header_version=%d  kernel_size=%d  ramdisk_size=%d"
              % (len(raw), hv, ks, rs))
        print("[boot.img] sha256 = %s" % hashlib.sha256(raw).hexdigest())
        k = raw[4096:4096 + ks]
        if k[:4] != b"\x02\x21\x4c\x18":
            die("kernel 區不是 LZ4 legacy(magic 應為 02 21 4c 18) -- 打包方式錯了")
        blk = struct.unpack_from("<I", k, 4)[0]
        if blk != len(k) - 8:
            print("[warn] LZ4 區塊長度 %d != 檔案長度-8 %d" % (blk, len(k) - 8))
        print("[boot.img] LZ4 legacy OK,尾端 padding 全零 = %s"
              % (set(raw[4096 + ks:]) <= {0}))
        try:
            import subprocess, tempfile, os
            t = tempfile.NamedTemporaryFile(suffix=".lz4", delete=False)
            t.write(k); t.close()
            fd = subprocess.run(["lz4", "-d", "-c", t.name],
                                capture_output=True).stdout
            os.unlink(t.name)
            if not fd:
                die("lz4 解壓失敗;請改直接檢查 KLIMT_UEFI.fd")
            return fd
        except FileNotFoundError:
            die("找不到 lz4 指令;請改直接檢查 KLIMT_UEFI.fd")
    return raw


def main():
    if len(sys.argv) < 2:
        print(__doc__); sys.exit(1)
    path = sys.argv[1]
    show_all = "--all" in sys.argv

    fd = load_fd(path)
    print("[FD] size=%d  sha256=%s" % (len(fd), hashlib.sha256(fd).hexdigest()))

    # FVMAIN_COMPACT 在 FD 的 0x8000
    outer = parse_fv(fd, 0x8000)
    fvimg = [f for f in outer if f[1] == 0x0B]
    if not fvimg:
        die("FVMAIN_COMPACT 內找不到 FIRMWARE_VOLUME_IMAGE")
    secs = parse_sections(fvimg[0][4])
    guided = [s for s in secs if s[0] == 0x02]
    if not guided:
        die("找不到 GUID_DEFINED section")
    sb = guided[0][2]
    g = str(uuid.UUID(bytes_le=sb[4:20]))
    if g != LZMA_GUID:
        die("壓縮 GUID 不是 LZMA:%s" % g)
    data_off = struct.unpack_from("<H", sb, 20)[0]
    inner = lzma.LZMADecompressor(format=lzma.FORMAT_ALONE).decompress(sb[data_off:])
    print("[FV] LZMA 壓縮後 %d bytes(FVMAIN_COMPACT 上限 3112960,約 %.1f%%)"
          % (len(sb), 100.0 * len(sb) / 3112960))
    print("[FV] FVMAIN 解壓後 %d bytes" % len(inner))

    files = parse_fv(inner, 0x10)
    print("[FV] 模組數 = %d" % len(files))

    rows, wdt_hits = [], []
    for idx, (fg, ftype, foff, fsize, body) in enumerate(files):
        name = module_name(body, fg)
        dep = None
        for stype, hdr, sec in parse_sections(body):
            if stype == 0x13:
                dep = sec[hdr:]
        rows.append((idx, name, dep, ftype))
        n = count_wdt_imm(body)
        if n:
            wdt_hits.append((idx, name, n))

    print("\n=== 重點模組的 DEPEX ===")
    for idx, name, dep, ftype in rows:
        if not (show_all or name in WATCH):
            continue
        if dep:
            note = decode_depex(dep)
        elif ftype == 0x05:
            note = "(DXE_CORE,不由 dispatcher 派發)"
        elif ftype == 0x09:
            note = "(UEFI_APPLICATION,由 BDS 載入,不由 dispatcher 派發)"
        else:
            note = "(DXE driver 無 DEPEX section ⇒ 依 PI 規範相依全部 Arch Protocol)"
        print("  %3d  %-24s %s" % (idx, name, note))

    print("\n=== 哪些模組用到 0x1C01xxxx(看門狗 0x1C010000、PMIF、VLP 時脈等都在這個區塊)===")
    if not wdt_hits:
        print("  (無) -- 注意:沒有任何停用 WDT 的程式碼,這顆映像只會重啟")
    for idx, name, n in wdt_hits:
        print("  %3d  %-24s %d 處立即數" % (idx, name, n))

    print("\n=== FDT 相依字串掃描(哪些模組會去裝置樹找硬體)===")
    NEEDLES = {
        b"arm,psci-0.2": "PSCI(ArmVirtMonitorLib) -- klimt 的 DT 只有 arm,psci-1.0,會失敗!",
        b"arm,pl031":    "PL031 RTC -- klimt 沒有",
        b"cfi-flash":    "NOR flash -- klimt 沒有",
        b"virtio,mmio":  "virtio -- klimt 沒有(找不到會安靜返回)",
        b"arm,gic-v3":   "GIC(正常,klimt 有)",
        b"arm,armv8-timer": "generic timer(正常,klimt 有)",
    }
    for needle, note in NEEDLES.items():
        owners = []
        for idx, (fg, ftype, foff, fsize, body) in enumerate(files):
            if needle in body:
                owners.append("%d:%s" % (idx, module_name(body, fg)))
        flag = "  <<<< " if (needle == b"arm,psci-0.2" and owners) else "  "
        print("%s%-18s %-28s %s" % (flag, needle.decode(),
                                    ",".join(owners) if owners else "(無)", note))

    print("\n=== monitor conduit 檢查(哪些模組含 HVC / SMC 指令)===")
    print("  klimt 的 DT 是 method=\"smc\"。KlimtPmProbeDxe 的 1 處 hvc 是刻意的探測;其他模組出現 hvc #0 就是 PcdMonitorConduitHvc 設錯了")
    HVC = 0xD4000002   # hvc #0
    SMC = 0xD4000003   # smc #0
    any_hit = False
    for idx, (fg, ftype, foff, fsize, body) in enumerate(files):
        h = s_count(body, HVC)
        m = s_count(body, SMC)
        if h or m:
            any_hit = True
            flag = "  <<<< 有 HVC!" if h and module_name(body, fg) != "KlimtPmProbeDxe" else ""
            print("  %3d  %-24s hvc=%d  smc=%d%s"
                  % (idx, module_name(body, fg), h, m, flag))
    if not any_hit:
        print("  (無任何模組含 hvc/smc 指令)")

    print("\n=== PrePi 的 patchable PCD(FD 內偏移)===")
    # PrePi 大小會變,所以用開頭兩個值(FV 位移 0x8000、DTB 預設 0x40000000)找出位置,不寫死位移
    pcd = fd.find(struct.pack("<QQ", 0x8000, 0x40000000), 0x8000, 0x40000)
    if pcd < 0:
        print("  (找不到 PCD 區塊)")
    for off, nm in ((0x00, "PcdFvBaseAddress"),
                    (0x08, "PcdDeviceTreeInitialBaseAddress"),
                    (0x18, "PcdSystemMemoryBase"),
                    (0x20, "PcdSystemMemorySize"),
                    (0x28, "PcdFdBaseAddress")):
        if pcd >= 0:
            print("  0x%05x %-32s = 0x%x" % (pcd + off, nm, struct.unpack_from("<Q", fd, pcd + off)[0]))

    # GIC base PCD 是否已填 -- 只在 PcdDxe 的 RAW section(DXE PCD 資料庫)裡找,避免誤判
    pcddb = None
    for idx, (fg, ftype, foff, fsize, body) in enumerate(files):
        if module_name(body, fg) == "PcdDxe":
            for stype, hdr, sec in parse_sections(body):
                if stype == 0x19:
                    pcddb = sec[hdr:]
                    break
    print("\n=== GIC base PCD 的建置期預設值(DXE PCD 資料庫,%s)===\n"
          "  注意：ArmVirtGicArchLib 會在執行期解析 DT 後 PcdSet64S,磁碟上是 0 不代表執行時是 0"
          % ("%d bytes" % len(pcddb) if pcddb else "找不到資料庫"))
    if pcddb:
        for val, nm in ((0x0C400000, "PcdGicDistributorBase"),
                        (0x0C440000, "PcdGicRedistributorsBase")):
            found = struct.pack("<Q", val) in pcddb
            print("  %-28s 0x%08X  %s" % (nm, val, "已寫死在建置期" if found else "建置期為 0(執行期由 lib 填)"))


if __name__ == "__main__":
    main()
