#!/system/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Ko_KO_CHICKEN
# klimt_dual_apply_v0_3.sh (2026-11-14) - APPLY the klimt dual-boot plan B made by preflight v0.3, one step at a time.
#   shrink   : re-check everything, stop the Android framework, shrink the /data f2fs online to NEWBLK blocks
#              (F2FS_IOC_RESIZE_FS, retried on EAGAIN), verify the on-disk superblock. GPT untouched. Then reboot.
#   gpt      : after that reboot: verify f2fs = NEWBLK and the GPT still equals the preflight backup, then write the
#              planned GPT with klimt_gpt (backup copy first, then primary; read back and verified), cross-check
#              with sgdisk 1.0.10. Then reboot.
#   check    : after that reboot: new partitions, userdata/dm sizes, f2fs, GPT - read only.
#   rollback : write the ORIGINAL GPT back (only if the disk holds exactly the planned GPT). f2fs stays small.
# Files in $DIR (pushed by the PC script): plan.env, gptplan/{old,new}_{primary,backup}.bin, rollback/ (made here),
# klimt_f2fs_resize, klimt_gpt, klimt_sgdisk. Output: $DIR/<step>_report.txt, last line "<STEP>: OK" or "<STEP>: FAILED ...".
# v0.3: the kernel shrinks by whole sections (old - n*512), so the result keeps the old 216-block tail:
#       expected block_count EXPBC = BC - ((BC-NEWBLK)/512)*512, and the used area (segment0 + segments*512)
#       must end at NEWBLK. v0.2 wrongly demanded block_count == NEWBLK.
# v0.2: the folder is handed back to the shell user (uid 2000) at the end, so adb push/pull keep working.
# Android mksh is 32-bit: all numbers are LBAs / 4 KiB blocks (< 2^31).
STEP=$1
DIR=${KLIMT_DIR:-/data/local/tmp/klimt_apply}
BIN=${KLIMT_BIN:-$DIR/klimt_f2fs_resize}
GT=${KLIMT_GT:-$DIR/klimt_gpt}
SG=${KLIMT_SG:-$DIR/klimt_sgdisk}
DATA=${KLIMT_DATA:-/data}
MOUNTS=${KLIMT_MOUNTS:-/proc/mounts}
STOPCMD=${KLIMT_STOP:-stop}
STARTCMD=${KLIMT_START:-start}
DROP=${KLIMT_DROP:-/proc/sys/vm/drop_caches}
SLEEP=${KLIMT_SLEEP:-2}
case "$STEP" in shrink|gpt|check|rollback) ;; *) echo "usage: $0 shrink|gpt|check|rollback"; exit 1;; esac
R="$DIR/${STEP}_report.txt"
rm -f "$R" "$DIR/${STEP}_done.txt"
log() { echo "$*" >> "$R"; }
done_() { log "$*"; echo "$*" > "$DIR/${STEP}_done.txt"; chown -R 2000:2000 "$DIR" 2>/dev/null; chmod -R u+rwX,go+rX "$DIR" 2>/dev/null; exit 0; }
fail() { done_ "$(echo "$STEP" | tr a-z A-Z): FAILED - $*"; }
isnum() { case "$1" in ''|*[!0-9]*) return 1;; esac; return 0; }
rd() { v=$(cat "$2" 2>/dev/null); isnum "$v" || fail "cannot read a number from $2"; eval "$1=\$v"; }
dropc() { sync; echo 3 > "$DROP" 2>/dev/null; }
sha() { sha256sum < "$1" | cut -c1-64; }
fval() { sed -n "s/^$1 \([0-9]*\)$/\1/p" "$2"; }

log "# klimt dual-boot apply v0.3 step=$STEP  $(date)"
log "kernel $(uname -r)  slot $(getprop ro.boot.slot_suffix 2>/dev/null)  boot_id $(cat /proc/sys/kernel/random/boot_id 2>/dev/null)"
[ -f "$DIR/plan.env" ] || fail "plan.env missing"
for k in DISK DEV TOT UN US UL NUE NUL BC NEWBLK DDEV N1 N2 N3 ES EE MS ME WS WE GPT_SHA256 NEW_PRIMARY_SHA256 NEW_BACKUP_SHA256 PRI_LBAS BAK_LBAS; do
  grep -q "^$k=" "$DIR/plan.env" || fail "plan.env has no $k"
done
. "$DIR/plan.env"
for k in TOT UN US UL NUE NUL BC NEWBLK N1 N2 N3 ES EE MS ME WS WE; do eval "isnum \"\$$k\"" || fail "plan.env $k is not a number"; done
PS=${PRI_LBAS%-*}; PE=${PRI_LBAS#*-}; BS=${BAK_LBAS%-*}; BE=${BAK_LBAS#*-}
isnum "$PS" && isnum "$PE" && isnum "$BS" && isnum "$BE" && [ "$PS" = 0 ] && [ "$BE" -eq $((TOT - 1)) ] || fail "bad GPT regions in plan.env"
"$BIN" > "$DIR/t.txt" 2>&1; grep -q '^klimt_f2fs_resize v0.5$' "$DIR/t.txt" || fail "klimt_f2fs_resize v0.5 cannot run"
"$GT" > "$DIR/t.txt" 2>&1; grep -q '^klimt_gpt v0.[12]$' "$DIR/t.txt" || fail "klimt_gpt cannot run"
"$SG" --version > "$DIR/t.txt" 2>&1; grep -q 'version 1\.0\.10' "$DIR/t.txt" || fail "sgdisk 1.0.10 cannot run"
rm -f "$DIR/t.txt"
[ "$(sha "$DIR/gptplan/new_primary.bin")" = "$NEW_PRIMARY_SHA256" ] || fail "gptplan/new_primary.bin does not match plan.env"
[ "$(sha "$DIR/gptplan/new_backup.bin")" = "$NEW_BACKUP_SHA256" ] || fail "gptplan/new_backup.bin does not match plan.env"
[ "$(cat "$DIR/gptplan/old_primary.bin" "$DIR/gptplan/old_backup.bin" | sha256sum | cut -c1-64)" = "$GPT_SHA256" ] || fail "gptplan/old_*.bin do not match plan.env"
[ -b "$DEV" ] || fail "$DEV is not a block device"
dropc
gpthash() { { dd if=$DEV bs=4096 count=$((PE + 1)) 2>/dev/null; dd if=$DEV bs=4096 skip=$BS count=$((BE - BS + 1)) 2>/dev/null; } | sha256sum | cut -c1-64; }
GH=$(gpthash)
NEWH=$(cat "$DIR/gptplan/new_primary.bin" "$DIR/gptplan/new_backup.bin" | sha256sum | cut -c1-64)
if [ "$GH" = "$GPT_SHA256" ]; then GSTATE=old; elif [ "$GH" = "$NEWH" ]; then GSTATE=new; else GSTATE=other; fi
log "GPT on disk: $GSTATE (sha256 ${GH%${GH#????????????????}})"
DLINE=$(grep " $DATA f2fs " "$MOUNTS" | head -n 1)
[ "${DLINE%% *}" = "$DDEV" ] || fail "$DATA is not the f2fs on $DDEV (mounts: $DLINE)"
"$BIN" info "$DDEV" > "$DIR/${STEP}_f2fs_info.txt" 2>&1
BCNOW=$(fval block_count "$DIR/${STEP}_f2fs_info.txt")
isnum "$BCNOW" || fail "cannot read the f2fs superblock of $DDEV"
"$BIN" statfs "$DATA" > "$DIR/${STEP}_statfs.txt" 2>&1
FBL=$(fval f_blocks "$DIR/${STEP}_statfs.txt"); FFR=$(fval f_bfree "$DIR/${STEP}_statfs.txt")
EXPBC=$(( BC - ((BC - NEWBLK) / 512) * 512 ))
fend() { s0=$(fval segment0_blkaddr "$1"); sc=$(fval segment_count "$1"); lb=$(fval log_blocks_per_seg "$1"); isnum "$s0" && isnum "$sc" && [ "$lb" = 9 ] && echo $(( s0 + sc * 512 )); }
FEND=$(fend "$DIR/${STEP}_f2fs_info.txt")
log "f2fs block_count $BCNOW, used area ends at block $FEND (plan: $BC -> $EXPBC, area end $NEWBLK)  statfs f_blocks $FBL f_bfree $FFR"
pdir() { for d in /sys/block/$DISK/$DISK*; do [ "$(cat $d/partition 2>/dev/null)" = "$1" ] && { echo $d; return; }; done; }
UPD=$(pdir $UN); [ -n "$UPD" ] || fail "no sysfs entry for partition #$UN of $DISK"
rd SUS $UPD/start; rd SUL $UPD/size
SUS=$((SUS / 8)); SUL=$((SUL / 8))
DMB=${DDEV##*/}; rd DMS /sys/class/block/$DMB/size; DMS=$((DMS / 8))
log "kernel view: userdata #$UN start $SUS size $SUL LBAs, $DDEV $DMS blocks"
[ "$SUS" -eq "$US" ] || fail "userdata start in the kernel ($SUS) differs from the plan ($US)"

# ---------------------------------------------------------------- shrink
if [ "$STEP" = shrink ]; then
  [ "$GSTATE" = old ] || fail "the GPT is not the one from the preflight ($GSTATE); run a new preflight"
  [ "$SUL" -eq "$UL" ] && [ "$DMS" -eq "$UL" ] || fail "userdata/dm size is not the preflight size $UL"
  if [ "$BCNOW" -eq "$EXPBC" ] && [ "$FEND" = "$NEWBLK" ]; then done_ "SHRINK: OK (already shrunk: block_count $BCNOW, area end $FEND; nothing to do)"; fi
  [ "$BCNOW" -eq "$BC" ] || fail "f2fs has $BCNOW blocks, the preflight saw $BC"
  case "$DLINE" in *checkpoint=disable*) fail "$DATA is mounted with checkpoint=disable";; esac
  if ls "$DATA"/gsi/ota/* >/dev/null 2>&1 || ls /metadata/ota/snapshots/* >/dev/null 2>&1; then fail "an OTA update is pending or not merged"; fi
  RR=$(echo "$DLINE" | sed -n 's/.*reserve_root=\([0-9]*\).*/\1/p'); isnum "$RR" || RR=0
  NEED=$(( (BC - NEWBLK) + (FBL - FFR) + RR + 524288 ))
  log "space: need $NEED of $FBL blocks"
  [ "$NEED" -le "$FBL" ] || fail "not enough free space any more (need $NEED of $FBL)"
  S0=$(date +%s)
  find "$DATA" -xdev -type f 2>/dev/null | "$BIN" pinscan $NEWBLK > "$DIR/shrink_pinscan.txt" 2>&1
  SUM=$(grep '^SUMMARY ' "$DIR/shrink_pinscan.txt"); log "pinscan: $SUM ($(( $(date +%s) - S0 )) s)"
  case "$SUM" in *" pinned_beyond_or_unknown 0") ;; *) fail "a pinned file lies beyond the new end (see shrink_pinscan.txt)";; esac
  log "stopping the Android framework (screen goes black; adb stays)"
  $STOPCMD >> "$R" 2>&1; sleep 5; sync
  T0=$(date +%s); n=0; ok=0
  while [ $n -lt 30 ]; do
    n=$((n + 1))
    "$BIN" resize "$DATA" $NEWBLK --yes > "$DIR/r.txt" 2>&1
    log "resize try $n ($(( $(date +%s) - T0 )) s): $(tr '\n' ' ' < "$DIR/r.txt")"
    if grep -q '^RESIZE OK$' "$DIR/r.txt"; then ok=1; break; fi
    grep -q 'errno=11$' "$DIR/r.txt" || break          # only EAGAIN (GC busy / pinned) is retried
    sleep $SLEEP
  done
  rm -f "$DIR/r.txt"
  log "resize finished after $(( $(date +%s) - T0 )) s"
  dropc
  "$BIN" info "$DDEV" > "$DIR/shrink_f2fs_after.txt" 2>&1; "$BIN" statfs "$DATA" > "$DIR/shrink_statfs_after.txt" 2>&1
  BCA=$(fval block_count "$DIR/shrink_f2fs_after.txt"); FBA=$(fval f_blocks "$DIR/shrink_statfs_after.txt")
  FENDA=$(fend "$DIR/shrink_f2fs_after.txt")
  log "after: f2fs block_count $BCA (expected $EXPBC), used area ends at $FENDA (expected $NEWBLK)  statfs f_blocks $FBA f_bfree $(fval f_bfree "$DIR/shrink_statfs_after.txt")"
  if [ $ok -ne 1 ]; then $STARTCMD >> "$R" 2>&1; fail "the kernel did not shrink /data (block_count $BCA); framework restarted, nothing else changed"; fi
  [ "$BCA" = "$EXPBC" ] && [ "$FENDA" = "$NEWBLK" ] || fail "resize reported OK but the superblock says block_count $BCA / area end $FENDA, not $EXPBC / $NEWBLK (do NOT write the GPT; reboot and read the report)"
  [ "$(gpthash)" = "$GPT_SHA256" ] || fail "the GPT changed during the shrink?!"
  done_ "SHRINK: OK ($BC -> $BCA blocks). Reboot, check Android, then run the gpt step."
fi

# ---------------------------------------------------------------- gpt
if [ "$STEP" = gpt ]; then
  [ "$GSTATE" = new ] && done_ "GPT: OK (the planned GPT is already on the disk; reboot and run check)"
  [ "$GSTATE" = old ] || fail "the GPT is neither the preflight one nor the planned one; nothing written"
  [ "$BCNOW" -eq "$EXPBC" ] && [ "$FEND" = "$NEWBLK" ] || fail "f2fs has block_count $BCNOW / area end $FEND, not $EXPBC / $NEWBLK: run the shrink step first"
  [ "$FBL" -le "$NUL" ] || fail "statfs reports $FBL blocks (> $NUL)"
  [ "$BCNOW" -le "$NUL" ] || fail "f2fs ($BCNOW blocks) would not fit the new userdata ($NUL)"
  rd RO /sys/block/$DISK/ro; [ "$RO" = 0 ] || fail "$DEV is read-only"
  "$GT" show $DEV > "$DIR/gpt_before.txt" 2>&1; grep -q '^VERIFY OK$' "$DIR/gpt_before.txt" || fail "the current GPT does not verify"
  mkdir -p "$DIR/rollback"
  cp "$DIR/gptplan/new_primary.bin" "$DIR/rollback/old_primary.bin"; cp "$DIR/gptplan/new_backup.bin" "$DIR/rollback/old_backup.bin"
  cp "$DIR/gptplan/old_primary.bin" "$DIR/rollback/new_primary.bin"; cp "$DIR/gptplan/old_backup.bin" "$DIR/rollback/new_backup.bin"
  sync
  log "writing the GPT (backup copy first, then primary) ..."
  "$GT" write $DEV "$DIR/gptplan" --yes > "$DIR/gpt_write.txt" 2>&1
  cat "$DIR/gpt_write.txt" >> "$R"
  dropc
  "$GT" show $DEV > "$DIR/gpt_after.txt" 2>&1
  GH2=$(gpthash)
  $SG -v $DEV > "$DIR/gpt_sgdisk_verify.txt" 2>&1; $SG -p $DEV > "$DIR/gpt_sgdisk_table.txt" 2>&1
  grep '^[HD] ' "$DIR/gpt_after.txt" >> "$R"
  grep -E '^P (9[6-9]|100) ' "$DIR/gpt_after.txt" >> "$R"
  grep -q '^WRITE OK$' "$DIR/gpt_write.txt" || fail "klimt_gpt write did not finish (GPT on disk now: $([ "$GH2" = "$NEWH" ] && echo planned || ([ "$GH2" = "$GPT_SHA256" ] && echo original || echo MIXED))). Do NOT reboot; read the report"
  [ "$GH2" = "$NEWH" ] || fail "the disk does not hold the planned GPT after writing. Do NOT reboot; read the report"
  grep -q '^VERIFY OK$' "$DIR/gpt_after.txt" || fail "the written GPT does not verify. Do NOT reboot; read the report"
  grep -q 'No problems found' "$DIR/gpt_sgdisk_verify.txt" || fail "sgdisk 1.0.10 reports problems in the written GPT. Do NOT reboot; read the report"
  grep -q 'holds up to 100 entries' "$DIR/gpt_sgdisk_table.txt" || log "warning: sgdisk table size line: $(grep 'holds up to' "$DIR/gpt_sgdisk_table.txt")"
  done_ "GPT: OK (planned GPT written and verified). Reboot, then run the check step."
fi

# ---------------------------------------------------------------- rollback
if [ "$STEP" = rollback ]; then
  [ "$GSTATE" = old ] && done_ "ROLLBACK: OK (the original GPT is already on the disk)"
  [ "$GSTATE" = new ] || fail "the GPT is neither the planned nor the original one; nothing written"
  [ -f "$DIR/rollback/new_primary.bin" ] || fail "rollback files missing"
  "$GT" write $DEV "$DIR/rollback" --yes > "$DIR/rollback_write.txt" 2>&1; cat "$DIR/rollback_write.txt" >> "$R"
  dropc
  [ "$(gpthash)" = "$GPT_SHA256" ] || fail "the disk does not hold the original GPT after writing. Do NOT reboot; read the report"
  done_ "ROLLBACK: OK (original GPT back; f2fs stays $BCNOW blocks). Reboot."
fi

# ---------------------------------------------------------------- check
NB=0; bad() { NB=$((NB + 1)); log "PROBLEM $NB: $*"; }
[ "$GSTATE" = new ] || bad "the disk does not hold the planned GPT ($GSTATE)"
"$GT" show $DEV > "$DIR/check_gpt.txt" 2>&1; grep -q '^VERIFY OK$' "$DIR/check_gpt.txt" || bad "the GPT does not verify"
$SG -v $DEV > "$DIR/check_sgdisk.txt" 2>&1; grep -q 'No problems found' "$DIR/check_sgdisk.txt" || bad "sgdisk reports problems"
[ "$SUL" -eq "$NUL" ] && log "userdata #$UN: $SUS +$SUL LBAs OK" || bad "kernel userdata size $SUL, expected $NUL (reboot not done yet?)"
[ "$DMS" -eq "$NUL" ] && log "$DDEV: $DMS blocks OK" || bad "$DDEV has $DMS blocks, expected $NUL"
[ "$BCNOW" -le "$DMS" ] && [ "$BCNOW" -ge "$NEWBLK" ] && [ -n "$FEND" ] && [ "$FEND" -le "$DMS" ] && log "f2fs block_count $BCNOW, area end $FEND OK" || bad "f2fs block_count $BCNOW / area end $FEND (expected $NEWBLK..$DMS)"
for chk in "$N1 $ES $EE klimt_esp" "$N2 $MS $ME klimt_msr" "$N3 $WS $WE klimt_win"; do
  set -- $chk
  d=$(pdir $1)
  if [ -n "$d" ]; then
    s=$(cat $d/start); z=$(cat $d/size)
    [ "$s" -eq $(( $2 * 8 )) ] && [ "$z" -eq $(( ($3 - $2 + 1) * 8 )) ] && log "${d##*/} #$1 ($4): LBA $2-$3 OK" || bad "${d##*/} is at $s/$z (512-byte units)"
  else bad "the kernel shows no partition #$1 ($4)"; fi
  [ -e /dev/block/by-name/$4 ] && log "  /dev/block/by-name/$4 -> $(readlink /dev/block/by-name/$4)" || log "  (no /dev/block/by-name/$4 link; harmless)"
done
[ $NB -eq 0 ] && done_ "CHECK: OK - Android runs on the smaller userdata and the 3 new partitions exist" || done_ "CHECK: FAILED - $NB problem(s)"
