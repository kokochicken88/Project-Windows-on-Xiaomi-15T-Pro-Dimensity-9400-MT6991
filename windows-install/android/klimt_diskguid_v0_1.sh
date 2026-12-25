#!/system/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Ko_KO_CHICKEN
# klimt_diskguid_v0_1.sh (2026-11-14) - give the LU2 GPT a real (random v4) disk GUID instead of all zeros.
# Windows needs it: with GUID 0, diskpart could online the disk but not clear its read-only attribute.
# Changes ONLY the 16 disk-GUID bytes and the header CRC of both GPT headers (klimt_gpt v0.2 "diskguid:random");
# every partition entry, the usable range and the table locations stay byte-identical (checked before writing).
# Saves the old regions and a rollback plan. Output $OUT/diskguid.txt, last line "DISKGUID: ...".
OUT=${KLIMT_OUT:-/data/local/tmp/klimt_diskguid}; BN=${KLIMT_BN:-/dev/block/by-name}
GT=${KLIMT_GT:-$OUT/klimt_gpt}; SG=${KLIMT_SG:-$OUT/klimt_sgdisk}; DROP=${KLIMT_DROP:-/proc/sys/vm/drop_caches}
R=$OUT/diskguid.txt; rm -f "$R" "$OUT/done.txt"
log() { echo "$*" >> "$R"; }
done_() { log "$*"; echo "$*" > "$OUT/done.txt"; chown -R 2000:2000 "$OUT" 2>/dev/null; chmod -R u+rwX,go+rX "$OUT" 2>/dev/null; exit 0; }
"$GT" > "$OUT/t.txt" 2>&1; grep -q '^klimt_gpt v0.2$' "$OUT/t.txt" || done_ "DISKGUID: FAILED - klimt_gpt v0.2 cannot run"
"$SG" --version 2>&1 | grep -q 'version 1\.0\.10' || done_ "DISKGUID: FAILED - sgdisk 1.0.10 cannot run"
UB=$(readlink -f $BN/userdata); UB=${UB##*/}
DISK=$(basename "$(dirname "$(readlink -f /sys/class/block/$UB)")")
DEV=/dev/block/$DISK; [ -b "$DEV" ] || DEV=/dev/$DISK
TOT=$(cat /sys/block/$DISK/size); TOT=$((TOT / 8))
log "# klimt diskguid v0.1 $(date)  disk $DEV  total $TOT"
[ "$TOT" -eq 64577536 ] || done_ "DISKGUID: FAILED - $DISK has $TOT LBAs, expected 64577536"
sync; echo 3 > $DROP 2>/dev/null
"$GT" show $DEV > "$OUT/before.txt" 2>&1
grep '^[HD] ' "$OUT/before.txt" >> "$R"
grep -q '^VERIFY OK$' "$OUT/before.txt" || done_ "DISKGUID: FAILED - the current GPT does not verify; nothing written"
grep -q '^H primary .* count 100 esz 128 ' "$OUT/before.txt" || done_ "DISKGUID: FAILED - the GPT is not the 100-entry dual-boot table; nothing written"
grep -q '^P 100 39407360 64573183 .* klimt_win$' "$OUT/before.txt" || done_ "DISKGUID: FAILED - klimt_win is not where planned; nothing written"
if ! grep -q '^H primary .* disk_guid 00000000-0000-0000-0000-000000000000 ' "$OUT/before.txt"; then
  done_ "DISKGUID: OK - the disk already has a GUID ($(sed -n 's/^H primary .* disk_guid \([^ ]*\) .*/\1/p' "$OUT/before.txt")), nothing to do"
fi
rm -rf "$OUT/plan" "$OUT/rollback"; mkdir -p "$OUT/plan" "$OUT/rollback"
"$GT" plan $DEV "$OUT/plan" 100 diskguid:random > "$OUT/plan.txt" 2>&1
grep -q '^PLAN OK$' "$OUT/plan.txt" || done_ "DISKGUID: FAILED - plan: $(grep '^ERROR' "$OUT/plan.txt" | head -n 1); nothing written"
"$GT" showfiles "$OUT/plan/new_primary.bin" "$OUT/plan/new_backup.bin" $TOT > "$OUT/new.txt" 2>&1
grep -q '^VERIFY OK$' "$OUT/new.txt" || done_ "DISKGUID: FAILED - the planned GPT does not verify; nothing written"
grep '^P ' "$OUT/before.txt" > "$OUT/rows_before.txt"; grep '^P ' "$OUT/new.txt" > "$OUT/rows_new.txt"
cmp -s "$OUT/rows_before.txt" "$OUT/rows_new.txt" || done_ "DISKGUID: FAILED - the plan would change partition entries; nothing written"
hx() { grep "^H $1 " "$2" | sed 's/ disk_guid [^ ]* hcrc [0-9A-F]* / /'; }
for w in primary backup; do [ "$(hx $w "$OUT/before.txt")" = "$(hx $w "$OUT/new.txt")" ] || done_ "DISKGUID: FAILED - the $w header would change more than the GUID; nothing written"; done
NG=$(sed -n 's/^H primary .* disk_guid \([^ ]*\) .*/\1/p' "$OUT/new.txt")
log "new disk GUID: $NG"
cp "$OUT/plan/new_primary.bin" "$OUT/rollback/old_primary.bin"; cp "$OUT/plan/new_backup.bin" "$OUT/rollback/old_backup.bin"
cp "$OUT/plan/old_primary.bin" "$OUT/rollback/new_primary.bin"; cp "$OUT/plan/old_backup.bin" "$OUT/rollback/new_backup.bin"
sync
"$GT" write $DEV "$OUT/plan" --yes > "$OUT/write.txt" 2>&1; cat "$OUT/write.txt" >> "$R"
sync; echo 3 > $DROP 2>/dev/null
"$GT" show $DEV > "$OUT/after.txt" 2>&1; grep '^H ' "$OUT/after.txt" >> "$R"
$SG -v $DEV > "$OUT/sgdisk.txt" 2>&1
grep -q '^WRITE OK$' "$OUT/write.txt" || done_ "DISKGUID: FAILED - write did not finish (see write.txt). Do NOT reboot; read the report"
grep -q '^VERIFY OK$' "$OUT/after.txt" || done_ "DISKGUID: FAILED - the written GPT does not verify. Do NOT reboot; read the report"
grep -q "^H primary .* disk_guid $NG " "$OUT/after.txt" && grep -q "^H backup .* disk_guid $NG " "$OUT/after.txt" || done_ "DISKGUID: FAILED - read-back GUID differs. Do NOT reboot; read the report"
grep '^P ' "$OUT/after.txt" | cmp -s - "$OUT/rows_before.txt" || done_ "DISKGUID: FAILED - partition entries differ after writing. Do NOT reboot; read the report"
grep -q 'No problems found' "$OUT/sgdisk.txt" || done_ "DISKGUID: FAILED - sgdisk 1.0.10 reports problems. Do NOT reboot; read the report"
done_ "DISKGUID: OK - disk GUID $NG written to both headers and verified; all 100 entries unchanged"
