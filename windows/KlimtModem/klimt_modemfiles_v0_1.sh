#!/system/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026-2027 Ko_KO_CHICKEN
# klimt_modemfiles_v0_1.sh - copies the files the modem asks for; started by klimt_modemfiles_v0_1.ps1 (root).
# Only reads the phone's own folders. The result holds your IMEI and radio calibration: keep it private.
R="${KLIMT_ROOT:-}"
OUT="${1:-/data/local/tmp/klimt_modemfiles}"
umask 077
fail() { echo "MODEMFILES: FAILED - $1" > "$OUT/done.txt"; exit 1; }
mkdir -p "$OUT/fs" || exit 1
take() {                       # <folder in the copy> <folder on the phone>
  mkdir -p "$OUT/fs/$1" || fail "no space"
  [ -d "$R$2" ] || return 0
  cp -r "$R$2/." "$OUT/fs/$1/" || fail "cannot read $2"
}
take nvdata_md         /mnt/vendor/nvdata/md
take protect_f_md      /mnt/vendor/protect_f/md
take protect_s_md      /mnt/vendor/protect_s/md
take nvdata_md_cmn     /mnt/vendor/nvdata/md_cmn
take data_vendor_mdlpm /data/vendor/mdlpm
mkdir -p "$OUT/fs/vendor_etc_mdota"
[ -s "$OUT/fs/nvdata_md/NVRAM/NVD_IMEI/NV01_000" ] || fail "nvdata/md is not complete"
N=$(find "$OUT/fs" -type f | wc -l)
[ "$N" -ge 100 ] || fail "only $N files found"
(cd "$OUT" && tar -cf modemfiles.tar fs) || fail "tar"
rm -rf "$OUT/fs"
NAME="$(getprop ro.product.vendor.name 2>/dev/null)"
echo "MODEMFILES: OK - $((N)) files, ro.product.vendor.name=$NAME" > "$OUT/done.txt"
