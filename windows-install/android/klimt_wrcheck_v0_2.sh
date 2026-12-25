#!/system/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Ko_KO_CHICKEN
# klimt_wrcheck_v0_2.sh (2026-11-14) - READ-ONLY check that KlimtUfs v0.5 in WinPE wrote exactly one block and
# nothing else. Run "before" in Android BEFORE booting WinPE, "after" when back in Android.
#   It hashes: LU0 + LU1 (preloader, whole), GPT primary (LBA 0-7) and backup (last 8 LBAs), the write-test block
#   (LBA 64573184), the other 247 free LBAs before flashinfo, flashinfo, the last 16 MiB of userdata, the first
#   16 MiB of klimt_esp, all of klimt_msr, the first and last 16 MiB of klimt_win.
#   "after": every region must be unchanged, except the test block, which must be exactly the v0.5 pattern.
# v0.2: optional 2nd argument = comma list of regions that MUST change (e.g. "esp-head" after the ESP write test);
#       a listed region that did not change is reported as a problem. The test block may stay at the v0.5 pattern.
# Output: $OUT/<step>.txt, last line "WRCHECK: ..." . Android mksh is 32-bit: everything in 4 KiB LBAs.
STEP=$1; EXPECT=",$2,"; OUT=${KLIMT_OUT:-/data/local/tmp/klimt_wrcheck}; BN=${KLIMT_BN:-/dev/block/by-name}
PAT=ab0aaf2d44ef1fca1d11e620c3b107e75d5cea9c73035895d0f8849f99422701
case "$STEP" in before|after) ;; *) echo "usage: $0 before|after"; exit 1;; esac
mkdir -p "$OUT"; R="$OUT/$STEP.txt"; rm -f "$R" "$OUT/${STEP}_done.txt"
log() { echo "$*" >> "$R"; }
done_() { log "$*"; echo "$*" > "$OUT/${STEP}_done.txt"; chown -R 2000:2000 "$OUT" 2>/dev/null; chmod -R u+rwX,go+rX "$OUT" 2>/dev/null; exit 0; }
UB=$(readlink -f $BN/userdata); UB=${UB##*/}
DISK=$(basename "$(dirname "$(readlink -f /sys/class/block/$UB)")")
DEV=/dev/block/$DISK; [ -b "$DEV" ] || DEV=/dev/$DISK
[ -b "$DEV" ] || done_ "WRCHECK: FAILED - no block device for $DISK"
TOT=$(cat /sys/block/$DISK/size); TOT=$((TOT / 8))
[ "$TOT" -eq 64577536 ] || done_ "WRCHECK: FAILED - $DISK has $TOT LBAs, expected 64577536"
h() { dd if=$1 bs=4096 skip=$2 count=$3 2>/dev/null | sha256sum | cut -c1-64; }
log "# klimt wrcheck v0.2 $STEP $(date)  disk $DEV  boot_id $(cat /proc/sys/kernel/random/boot_id)"
: > "$OUT/$STEP.hash"
reg() { echo "$1 $(h $2 $3 $4)" >> "$OUT/$STEP.hash"; }
for lu in sda sdb; do
  s=$(cat /sys/block/$lu/size 2>/dev/null)
  if [ "$s" = 8192 ]; then reg "$lu-whole" /dev/block/$lu 0 1024; else log "note: $lu size '$s' (not 4 MiB), skipped"; fi
done
reg gpt-primary $DEV 0 8
reg gpt-backup $DEV $((TOT - 8)) 8
reg testblock $DEV 64573184 1
reg gap-rest $DEV 64573185 247
reg flashinfo $DEV 64573432 4096
reg userdata-tail $DEV 39268096 4096
reg esp-head $DEV 39272192 4096
reg msr-all $DEV 39403264 4096
reg win-head $DEV 39407360 4096
reg win-tail $DEV 64569088 4096
cat "$OUT/$STEP.hash" >> "$R"
dd if=$DEV bs=4096 skip=64573184 count=1 2>/dev/null | head -c 48 | od -A d -c | head -3 >> "$R"
if [ "$STEP" = before ]; then
  [ "$(sed -n 's/^testblock //p' "$OUT/before.hash")" = "$PAT" ] && log "note: the test block already holds the v0.5 pattern"
  done_ "WRCHECK: BEFORE saved ($(wc -l < "$OUT/before.hash") regions). Now boot WinPE with KlimtUfs v0.5, then run after."
fi
[ -f "$OUT/before.hash" ] || done_ "WRCHECK: FAILED - no before.hash (run before first)"
NB=0
while read -r name val; do
  b=$(sed -n "s/^$name //p" "$OUT/before.hash")
  if [ "$name" = testblock ]; then
    if [ "$val" = "$PAT" ]; then log "  testblock: v0.5 pattern written (write path OK)"
    elif [ "$val" = "$b" ]; then log "  testblock: UNCHANGED (the self-test write did not reach the disk)"; NB=$((NB + 1))
    else log "  testblock: CHANGED BUT NOT THE PATTERN"; NB=$((NB + 1)); fi
  else
    case "$EXPECT" in
      *",$name,"*) if [ "$val" != "$b" ]; then log "  $name: changed (expected)"; else log "  $name: UNCHANGED but a change was expected"; NB=$((NB + 1)); fi;;
      *) if [ "$val" = "$b" ]; then log "  $name: unchanged"; else log "  $name: CHANGED  ($b -> $val)"; NB=$((NB + 1)); fi;;
    esac
  fi
done < "$OUT/after.hash"
[ $NB -eq 0 ] && done_ "WRCHECK: PASS - only the expected regions changed (test block${2:+, $2}), everything else is unchanged" || done_ "WRCHECK: FAILED - $NB region(s) differ (see above)"
