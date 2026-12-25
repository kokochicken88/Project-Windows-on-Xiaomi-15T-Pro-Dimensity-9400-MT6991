#!/system/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Ko_KO_CHICKEN
# klimt_espcheck_v0_1.sh (2026-11-14) - Android side of the KlimtUfs v0.5 ESP write test. READ-ONLY: mounts klimt_esp
# (partition #98, must start at LBA 39272192) as vfat ro, checks every test file against the PC manifest with Linux's
# own UFS driver, unmounts. Output $OUT/espcheck.txt, last line "ESPCHECK: ...".
OUT=${KLIMT_OUT:-/data/local/tmp/klimt_espcheck}; BN=${KLIMT_BN:-/dev/block/by-name}; MP=$OUT/mnt
R=$OUT/espcheck.txt; rm -f "$R" "$OUT/done.txt"; mkdir -p "$OUT"
log() { echo "$*" >> "$R"; }
done_() { log "$*"; echo "$*" > "$OUT/done.txt"; chown -R 2000:2000 "$OUT" 2>/dev/null; chmod -R u+rwX,go+rX "$OUT" 2>/dev/null; exit 0; }
[ -f "$OUT/manifest.txt" ] || done_ "ESPCHECK: FAILED - manifest.txt was not pushed"
UB=$(readlink -f $BN/userdata); UB=${UB##*/}
DISK=$(basename "$(dirname "$(readlink -f /sys/class/block/$UB)")")
P=; for d in /sys/block/$DISK/$DISK*; do [ "$(cat $d/partition 2>/dev/null)" = 98 ] && P=${d##*/}; done
[ -n "$P" ] || done_ "ESPCHECK: FAILED - no partition #98 on $DISK"
ST=$(cat /sys/block/$DISK/$P/start)
[ "$ST" = 314177536 ] || done_ "ESPCHECK: FAILED - #98 ($P) starts at $ST (512-byte units), expected 314177536"
DEV=/dev/block/$P; [ -b "$DEV" ] || DEV=/dev/$P
log "# klimt espcheck v0.1 $(date)  klimt_esp = $DEV"
mkdir -p "$MP"
mount -t vfat -o ro,nodev,nosuid,noexec "$DEV" "$MP" >> "$R" 2>&1 || done_ "ESPCHECK: FAILED - could not mount $DEV read-only as vfat"
grep -q " $MP vfat ro," /proc/mounts || { umount "$MP"; done_ "ESPCHECK: FAILED - mount is not read-only"; }
ls -la "$MP" >> "$R" 2>&1
N=$(grep -c '^[0-9a-f]\{64\}  ' "$OUT/manifest.txt")
if [ -d "$MP/klimt_esptest" ]; then
  ( cd "$MP/klimt_esptest" && sha256sum -c "$OUT/manifest.txt" ) > "$OUT/check.txt" 2>&1
  OK=$(grep -c ': OK$' "$OUT/check.txt"); BADL=$(grep -v ': OK$' "$OUT/check.txt" | head -n 5)
else OK=0; BADL="no klimt_esptest folder on the ESP"; fi
umount "$MP"; rmdir "$MP" 2>/dev/null
log "files OK: $OK of $N"
[ -n "$BADL" ] && log "first problems: $BADL"
[ "$OK" = "$N" ] && [ "$N" -gt 0 ] && done_ "ESPCHECK: PASS - Linux reads all $N files on klimt_esp exactly as written by Windows" || done_ "ESPCHECK: FAILED - $OK of $N files OK"
