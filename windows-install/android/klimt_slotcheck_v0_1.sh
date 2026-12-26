#!/system/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Ko_KO_CHICKEN
# klimt_slotcheck_v0_1.sh - READ-ONLY comparison of the two boot slots. Writes only to $OUT.
#   Compares every <name>_<Android slot> with <name>_<other slot>. boot and init_boot may differ.
#   A larger partition counts as the same if the part beyond the smaller one is all zeros. The first 4 KiB of the
#   preloader partitions are skipped (they hold a header that differs between LU0 and LU1).
#   Only logo and rotfw may be empty in the other slot; then images made from the Android slot are saved.
# Output: $OUT/slotcheck.txt, last line "SLOTCHECK: READY | FILL | STOP ...".
OUT=${KLIMT_OUT:-/data/local/tmp/klimt_slotcheck}; BN=${KLIMT_BN:-/dev/block/by-name}
SX=${KLIMT_SLOT:-$(getprop ro.boot.slot_suffix)}
case "$SX" in _a) OX=_b;; _b) OX=_a;; *) SX=none;; esac
mkdir -p "$OUT"; R="$OUT/slotcheck.txt"; rm -f "$R" "$OUT/done.txt" "$OUT"/*.img
log() { echo "$*" >> "$R"; }
done_() { log "$*"; echo "$*" > "$OUT/done.txt"; chown -R 2000:2000 "$OUT" 2>/dev/null; chmod -R u+rwX,go+rX "$OUT" 2>/dev/null; exit 0; }
blocks() { if [ -b "$1" ]; then N=$(blockdev --getsize64 "$1"); else N=$(stat -L -c %s "$1"); fi; echo $((N / 4096)); }
sum() { dd if="$1" bs=4096 skip="$2" count="$3" 2>/dev/null | sha256sum | cut -c1-64; }                # file skip count
zero() { [ "$3" -le 0 ] || [ "$(dd if="$1" bs=4096 skip="$2" count="$3" 2>/dev/null | tr -d '\000' | head -c 1 | wc -c)" -eq 0 ]; }
[ "$SX" = none ] && done_ "SLOTCHECK: STOP - cannot tell which slot Android uses"
log "Android slot $SX, other slot $OX"
BAD=""; FILL=""; CNT=0; MUST=""
for A in "$BN"/*$SX; do
  [ -e "$A" ] || continue
  P=${A##*/}; P=${P%$SX}; B="$BN/$P$OX"
  case "$P" in boot|init_boot) log "skip  $P (may differ)"; continue;; esac
  if [ ! -e "$B" ]; then log "MISS  $P has no $OX"; BAD="$BAD $P"; continue; fi
  NA=$(blocks "$A"); NB=$(blocks "$B")
  if [ -z "$NA" ] || [ -z "$NB" ] || [ "$NA" -le 1 ] || [ "$NB" -le 1 ]; then log "ERR   $P cannot be read"; BAD="$BAD $P"; continue; fi
  M=$NA; [ "$NB" -lt "$M" ] && M=$NB
  S=0; case "$P" in preloader*) S=1;; esac
  CNT=$((CNT + 1)); MUST="$MUST $P "
  HA=$(sum "$A" $S $((M - S))); HB=$(sum "$B" $S $((M - S)))
  if [ "$HA" = "$HB" ] && zero "$A" $M $((NA - M)) && zero "$B" $M $((NB - M)); then
    if zero "$A" 0 $NA; then log "same  $P (empty in both)"; else log "same  $P $(echo $HA | cut -c1-16)"; fi
    continue
  fi
  case "$P" in logo|rotfw)
    if zero "$B" 0 $NB && zero "$A" $M $((NA - M)); then
      log "EMPTY $P$OX ($NB blocks)"; F="$OUT/$P$OX.img"
      dd if="$A" of="$F" bs=4096 count=$M 2>/dev/null
      [ "$(sum "$F" 0 $M)" = "$HA" ] || done_ "SLOTCHECK: STOP - could not save $P$OX.img"
      log "      saved $P$OX.img ($M blocks, sha256 $HA)"; FILL="$FILL $P$OX"; continue
    fi;; esac
  log "DIFF  $P"; BAD="$BAD $P"
done
for P in lk tee gz vendor_boot dtbo vbmeta logo; do case "$MUST$BAD " in *" $P "*) ;; *) log "MISS  $P was not found"; BAD="$BAD $P";; esac; done
[ -n "$BAD" ] && { rm -f "$OUT"/*.img; done_ "SLOTCHECK: STOP - different or missing:$BAD. Stay with one slot."; }
[ -n "$FILL" ] && done_ "SLOTCHECK: FILL - $CNT partitions compared, only these are empty:$FILL"
done_ "SLOTCHECK: READY - $CNT partitions compared, slot $OX is complete"
