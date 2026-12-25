#!/system/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Ko_KO_CHICKEN
# klimt_dual_preflight_v0_3.sh (2026-11-14) - READ-ONLY preflight for the klimt dual boot (plan B).
# v0.3: the phone's /system/bin/sgdisk is a stripped vold build (no -v/-p/-i/-P: all 10 blockers of v0.2). The GPT
#       is now read, verified and planned by klimt_gpt v0.1 (our own tool: it changes only the entry count 97->100,
#       the userdata last LBA, 3 new entries and the CRCs) and cross-checked with a full static sgdisk 1.0.10
#       (pushed as klimt_sgdisk, used read-only). The whole primary (LBA 0-7) and backup (LBA total-8..total-1)
#       GPT regions are saved and hashed (earlier backups missed 3 LBAs of the backup array).
# v0.2: every regular file in /data is checked for the pinned flag by one helper process (pinscan).
# Nothing is written to any partition and the file system is not changed. It computes the exact plan for
#   userdata (f2fs, shrunk online from its end, start unchanged) + klimt_esp + klimt_msr + klimt_win before flashinfo,
# checks free space, swap/pinned files in the range to be freed, OTA state and the GPT, and writes the new GPT
# into plan files only (the on-disk GPT is hashed before and after to prove nothing was written).
# Args: WIN_MiB [ESP_MiB] [MSR_MiB]. Android mksh is 32-bit: every number here is an LBA or 4 KiB block (< 2^31).
# Result: last line of report.txt is "PREFLIGHT: PASS" or "PREFLIGHT: BLOCKED (n)" with every reason listed above it.
WIN_MIB=${1:-98304}; ESP_MIB=${2:-512}; MSR_MIB=${3:-16}
OUT=${KLIMT_OUT:-/data/local/tmp/klimt_preflight}
BIN=${KLIMT_BIN:-/data/local/tmp/klimt_f2fs_resize}
GT=${KLIMT_GT:-/data/local/tmp/klimt_gpt}
SG=${KLIMT_SG:-/data/local/tmp/klimt_sgdisk}
BN=${KLIMT_BN:-/dev/block/by-name}
DATA=${KLIMT_DATA:-/data}
MOUNTS=${KLIMT_MOUNTS:-/proc/mounts}
SWAPS=${KLIMT_SWAPS:-/proc/swaps}
rm -rf "$OUT"; mkdir -p "$OUT" || exit 1
R="$OUT/report.txt"
NB=0
log() { echo "$*" >> "$R"; }
block() { NB=$((NB + 1)); log "BLOCKER $NB: $*"; }
finish() {
  if [ $NB -eq 0 ]; then log "PREFLIGHT: PASS"; else log "PREFLIGHT: BLOCKED ($NB)"; fi
  chown -R 2000:2000 "$OUT" 2>/dev/null; chmod -R u+rwX,go-rwx "$OUT" 2>/dev/null
  echo DONE > "$OUT/done.txt"; chown 2000:2000 "$OUT/done.txt" 2>/dev/null
  exit 0
}
fatal() { block "$*"; finish; }
isnum() { case "$1" in ''|*[!0-9]*) return 1;; esac; return 0; }
rd() { v=$(cat "$2" 2>/dev/null); isnum "$v" || fatal "cannot read a number from $2"; eval "$1=\$v"; }
field() { sed -n "s/^$1: *//p" | head -n 1; }
hv() { "$BIN" "$1" "$2" 2>/dev/null | sed -n "s/^$3 \([0-9]*\)$/\1/p"; }

log "# klimt dual-boot preflight v0.3 $(date)  READ ONLY - nothing is written"
log "kernel $(uname -r)  selinux $(getenforce 2>/dev/null)  slot $(getprop ro.boot.slot_suffix 2>/dev/null)"
"$BIN" > "$OUT/helper.txt" 2>&1
grep -q '^klimt_f2fs_resize v0.5$' "$OUT/helper.txt" || fatal "klimt_f2fs_resize v0.5 cannot run (rc=$?)"
"$GT" > "$OUT/gpt_tool.txt" 2>&1
grep -q '^klimt_gpt v0.[12]$' "$OUT/gpt_tool.txt" || fatal "klimt_gpt cannot run"
"$SG" --version > "$OUT/sgdisk_version.txt" 2>&1
log "sgdisk: $SG  $(head -n 1 "$OUT/sgdisk_version.txt")"
grep -q 'version 1\.0\.10' "$OUT/sgdisk_version.txt" || fatal "the full sgdisk 1.0.10 ($SG) cannot run"

# ---------------- disk geometry (sysfs, 512-byte units -> LBAs)
UB=$(readlink -f $BN/userdata); UB=${UB##*/}
FB=$(readlink -f $BN/flashinfo); FB=${FB##*/}
[ -n "$UB" ] && [ -e "/sys/class/block/$UB/partition" ] || fatal "cannot resolve userdata ($BN/userdata -> $UB)"
[ -n "$FB" ] && [ -e "/sys/class/block/$FB/partition" ] || fatal "cannot resolve flashinfo ($BN/flashinfo -> $FB)"
DISK=$(basename "$(dirname "$(readlink -f /sys/class/block/$UB)")")
[ "$DISK" = "$(basename "$(dirname "$(readlink -f /sys/class/block/$FB)")")" ] || fatal "userdata and flashinfo are on different disks"
DEV=/dev/block/$DISK
[ -b "$DEV" ] || DEV=/dev/$DISK
[ -b "$DEV" ] || fatal "no block device node for $DISK"
rd LBS /sys/block/$DISK/queue/logical_block_size
[ "$LBS" -eq 4096 ] || fatal "logical block size is $LBS, the plan expects 4096"
K=8; MIB=256
rd UN /sys/class/block/$UB/partition; rd FN /sys/class/block/$FB/partition
rd US /sys/class/block/$UB/start; rd UL /sys/class/block/$UB/size
rd FS /sys/class/block/$FB/start; rd FL /sys/class/block/$FB/size
rd TOT /sys/block/$DISK/size
US=$((US / K)); UL=$((UL / K)); UE=$((US + UL - 1)); FS=$((FS / K)); FL=$((FL / K)); FE=$((FS + FL - 1)); TOT=$((TOT / K))
MAXN=0
for f in /sys/block/$DISK/$DISK*/partition; do rd n "$f"; [ "$n" -gt $MAXN ] && MAXN=$n; done
log "disk $DEV ($DISK) lbs=$LBS total=$TOT LBAs  userdata #$UN $US-$UE ($((UL / MIB)) MiB)  flashinfo #$FN $FS-$FE  highest #$MAXN"
[ $((UE + 1)) -eq $FS ] || block "flashinfo does not directly follow userdata"
[ "$FN" -eq "$MAXN" ] || block "flashinfo is not the highest-numbered partition"

# ---------------- plan (LBAs; 1 LBA = 4 KiB = 1 f2fs block)
WIN=$((WIN_MIB * MIB)); ESP=$((ESP_MIB * MIB)); MSR=$((MSR_MIB * MIB))
WE=$(( (FS / MIB) * MIB - 1 )); WS=$((WE - WIN + 1))
ME=$((WS - 1));                 MS=$((ME - MSR + 1))
EE=$((MS - 1));                 ES=$((EE - ESP + 1))
NUE=$((ES - 1));                NUL=$((NUE - US + 1))
NEWBLK=$(( (NUL / 512) * 512 ))
N1=$((MAXN + 1)); N2=$((MAXN + 2)); N3=$((MAXN + 3))
log "PLAN (LBA = 4 KiB):"
log "  #$UN userdata   $US-$NUE  $((NUL / MIB)) MiB (was $((UL / MIB)) MiB, start unchanged)  f2fs -> $NEWBLK blocks ($((NEWBLK / MIB)) MiB)"
log "  #$N1 klimt_esp  $ES-$EE  $ESP_MIB MiB  EF00"
log "  #$N2 klimt_msr  $MS-$ME  $MSR_MIB MiB  0C01"
log "  #$N3 klimt_win  $WS-$WE  $WIN_MIB MiB  0700"
log "  unused before flashinfo: $((FS - WE - 1)) LBAs;  #$FN flashinfo $FS-$FE unchanged"
[ $NUL -gt 0 ] && [ $NEWBLK -gt 0 ] || fatal "the plan leaves no room for userdata"

# ---------------- f2fs on /data
DLINE=$(grep " $DATA f2fs " "$MOUNTS" | head -n 1)
DDEV=${KLIMT_DATADEV:-${DLINE%% *}}
log "data: $DLINE"
[ -n "$DLINE" ] || block "$DATA is not a mounted f2fs"
[ -b "$DDEV" ] || fatal "data device $DDEV not found"
"$BIN" info "$DDEV" > "$OUT/f2fs_info.txt" 2>&1
"$BIN" statfs "$DATA" > "$OUT/f2fs_statfs.txt" 2>&1
cat "$OUT/f2fs_info.txt" "$OUT/f2fs_statfs.txt" >> "$R"
BC=$(sed -n 's/^block_count \([0-9]*\)$/\1/p' "$OUT/f2fs_info.txt")
SPS=$(sed -n 's/^segs_per_sec \([0-9]*\)$/\1/p' "$OUT/f2fs_info.txt")
LBPS=$(sed -n 's/^log_blocks_per_seg \([0-9]*\)$/\1/p' "$OUT/f2fs_info.txt")
FB_=$(sed -n 's/^f_blocks \([0-9]*\)$/\1/p' "$OUT/f2fs_statfs.txt")
FF=$(sed -n 's/^f_bfree \([0-9]*\)$/\1/p' "$OUT/f2fs_statfs.txt")
isnum "$BC" && isnum "$FB_" && isnum "$FF" || fatal "cannot read the f2fs superblock or usage of $DATA"
[ "$SPS" = 1 ] && [ "$LBPS" = 9 ] || block "unexpected f2fs geometry (segs_per_sec=$SPS log_blocks_per_seg=$LBPS); the 512-block alignment would be wrong"
DMB=${DDEV##*/}
if [ -e "/sys/block/$DMB/size" ]; then
  rd DS /sys/block/$DMB/size; DS=$((DS / K))
  log "data device $DDEV: $DS blocks; userdata partition: $UL LBAs"
  [ "$DS" -eq "$UL" ] || block "data device size ($DS) differs from the userdata partition ($UL): not a plain 1:1 mapping"
fi
[ "$BC" -le "$UL" ] || block "f2fs block_count ($BC) is larger than the partition ($UL)"
[ "$NEWBLK" -lt "$BC" ] || block "new size ($NEWBLK) is not smaller than the current f2fs ($BC)"
RR=$(echo "$DLINE" | sed -n 's/.*reserve_root=\([0-9]*\).*/\1/p'); isnum "$RR" || RR=0
case "$DLINE" in *checkpoint=disable*) block "$DATA is mounted with checkpoint=disable (the kernel refuses to resize)";; esac
USED=$((FB_ - FF)); SHRINK=$((BC - NEWBLK)); MARGIN=524288
NEED=$((SHRINK + USED + RR + MARGIN))
log "space (4 KiB blocks): used=$USED shrink=$SHRINK reserve_root=$RR margin=$MARGIN -> need $NEED of $FB_"
log "after: about $(( (NEWBLK - USED - RR) / MIB )) MiB free for Android"
[ $NEED -le $FB_ ] || block "not enough free space in $DATA to give up $((SHRINK / MIB)) MiB"

# ---------------- swap / pinned / OTA files (they cannot be moved by the kernel's GC)
: > "$OUT/pinned.txt"; BEYOND=0
check_file() {   # $1 = file, $2 = why it is checked
  grep -q -F "$1 pinned=" "$OUT/pinned.txt" && return
  "$BIN" fileinfo "$1" > "$OUT/fi.tmp" 2>&1 || { log "  ? $1 ($2): fileinfo failed: $(head -n 1 "$OUT/fi.tmp")"; return; }
  P=$(sed -n 's/^pinned //p' "$OUT/fi.tmp"); E=$(sed -n 's/^end_block //p' "$OUT/fi.tmp")
  X=$(sed -n 's/^extents //p' "$OUT/fi.tmp"); F0=$(sed -n 's/^first_block //p' "$OUT/fi.tmp")
  echo "$1 pinned=$P extents=$X first=$F0 end=$E ($2)" >> "$OUT/pinned.txt"
  isnum "$E" && [ "$E" -gt "$NEWBLK" ] && BEYOND=$((BEYOND + 1))
  if [ "$P" = yes ] && isnum "$E" && [ "$E" -gt "$NEWBLK" ]; then
    block "pinned file $1 ($2) lies beyond the new end (block $E > $NEWBLK); the kernel cannot move it"
  elif [ "$P" = yes ]; then
    log "  pinned but inside the new size: $1 (end block $E)"
  fi
}
log "--- swap:"; cat "$SWAPS" >> "$R"
for f in $(sed -n '2,$s/^\([^ \t]*\)[ \t]*file.*/\1/p' "$SWAPS"); do case "$f" in "$DATA"/*) check_file "$f" "active swap file";; esac; done
for f in "$DATA"/extm/* "$DATA"/gsi/*/* "$DATA"/gsi/*.img; do [ -f "$f" ] && check_file "$f" "swap/gsi area"; done
if ls "$DATA"/gsi/ota/* >/dev/null 2>&1 || ls /metadata/ota/snapshots/* >/dev/null 2>&1; then
  block "an OTA update (Virtual A/B snapshot) is in progress or not merged: finish and reboot first"
fi
rm -f "$OUT/fi.tmp"
log "--- pinned files among all regular files on $DATA:"
S0=$(date +%s)
find "$DATA" -xdev -type f 2>/dev/null | "$BIN" pinscan $NEWBLK > "$OUT/pinscan.txt" 2> "$OUT/pinscan_err.txt"
SUM=$(grep '^SUMMARY ' "$OUT/pinscan.txt")
log "  $SUM  ($(( $(date +%s) - S0 )) s)"
[ -n "$SUM" ] || block "the pinned-file scan did not finish (see pinscan_err.txt)"
while read -r tag e f0 x path; do
  [ "$tag" = PINNED ] || continue
  if isnum "$e" && [ "$e" -le "$NEWBLK" ]; then
    log "  pinned, inside the new size: $path (blocks $f0-$e, $x extents)"
  else
    block "pinned file $path lies beyond the new end or could not be mapped (end block $e > $NEWBLK)"
  fi
done < "$OUT/pinscan.txt"
log "  find -size check (for the record): $(find "$DATA/preinstall" -maxdepth 1 -type f -size +131071 2>/dev/null | wc -l) of $(find "$DATA/preinstall" -maxdepth 1 -type f 2>/dev/null | wc -l) files in $DATA/preinstall matched -size +131071"


# ---------------- current GPT (klimt_gpt reads and verifies both copies; sgdisk 1.0.10 cross-checks read-only)
"$GT" show $DEV > "$OUT/gpt_show.txt" 2>&1
grep -q '^VERIFY OK$' "$OUT/gpt_show.txt" || fatal "the current GPT does not verify (see gpt_show.txt)"
grep '^[HD] ' "$OUT/gpt_show.txt" >> "$R"
set -- $(sed -n 's/^D total \([0-9]*\) primary_region 0-\([0-9]*\) backup_region \([0-9]*\)-\([0-9]*\)$/\1 \2 \3 \4/p' "$OUT/gpt_show.txt")
GTOT=$1; PEND=$2; BST=$3; BEND=$4
isnum "$GTOT" && isnum "$PEND" && isnum "$BST" && isnum "$BEND" || fatal "cannot read the GPT regions from gpt_show.txt"
[ "$GTOT" -eq "$TOT" ] && [ "$BEND" -eq $((TOT - 1)) ] || fatal "klimt_gpt disk size ($GTOT) differs from sysfs ($TOT)"
CNT=$(sed -n 's/^H primary .* count \([0-9]*\) esz 128 .*/\1/p' "$OUT/gpt_show.txt")
isnum "$CNT" || fatal "cannot read the entry count"
USED_E=$(grep -c '^P ' "$OUT/gpt_show.txt")
log "GPT: $CNT entries in the table, $USED_E used, highest partition #$MAXN; regions 0-$PEND and $BST-$BEND"
[ "$USED_E" -eq "$MAXN" ] || block "GPT has $USED_E used entries but sysfs shows partitions up to #$MAXN"
[ "$N3" -le 128 ] || block "the plan needs $N3 entries; the preloader accepts at most 128 (16 KiB) with 4 KiB sectors"
[ "$CNT" -le "$N3" ] || block "the table already has $CNT entries (> $N3)"
dd if=$DEV of="$OUT/gpt_primary.bin" bs=4096 count=$((PEND + 1)) 2>/dev/null
dd if=$DEV of="$OUT/gpt_backup.bin" bs=4096 skip=$BST count=$((BEND - BST + 1)) 2>/dev/null
H1=$(cat "$OUT/gpt_primary.bin" "$OUT/gpt_backup.bin" | sha256sum | cut -c1-64)
erow() { sed -n "s/^P $1 \\([0-9]*\\) \\([0-9]*\\) \\([^ ]*\\) \\([^ ]*\\) \\([^ ]*\\) \\(.*\\)$/\\1 \\2 \\3 \\4 \\5 \\6/p" "$2"; }
set -- $(erow $UN "$OUT/gpt_show.txt")
F1=$1; L1=$2; TYPE=$3; UGUID=$4; ATTR=$5; NAME=$6
log "userdata entry #$UN: $F1-$L1 type=$TYPE unique=$UGUID attr=$ATTR name=$NAME"
[ "$NAME" = userdata ] || block "partition #$UN is named '$NAME', not userdata"
[ "$F1" = "$US" ] && [ "$L1" = "$UE" ] || block "GPT sectors of #$UN ($F1-$L1) differ from sysfs ($US-$UE)"
set -- $(erow $FN "$OUT/gpt_show.txt")
[ "$1" = "$FS" ] && [ "$2" = "$FE" ] && [ "$6" = flashinfo ] || block "GPT entry #$FN ($*) is not flashinfo $FS-$FE"
for n in $N1 $N2 $N3; do grep -q "^P $n " "$OUT/gpt_show.txt" && block "partition #$n already exists"; done
log "  partition types in use: $(sed -n 's/^P [0-9]* [0-9]* [0-9]* \([^ ]*\) .*/\1/p' "$OUT/gpt_show.txt" | sort | uniq -c | sed 's/^ *//' | tr '\n' ' ')"

# independent check with the full sgdisk 1.0.10 (read-only: -v and -p never save)
$SG -v $DEV > "$OUT/sgdisk_verify.txt" 2>&1
grep -q "No problems found" "$OUT/sgdisk_verify.txt" || block "sgdisk 1.0.10 reports problems in the current GPT (see sgdisk_verify.txt)"
$SG -p $DEV > "$OUT/sgdisk_table.txt" 2>&1
CAP=$(sed -n 's/.*holds up to \([0-9]*\) entries.*/\1/p' "$OUT/sgdisk_table.txt")
[ "$CAP" = "$CNT" ] || block "sgdisk sees a table of '$CAP' entries, klimt_gpt sees $CNT"
sed -n 's/^ *\([0-9]\{1,\}\) \{1,\}\([0-9]\{1,\}\) \{1,\}\([0-9]\{1,\}\) .*  \([^ ]*\)$/\1 \2 \3 \4/p' "$OUT/sgdisk_table.txt" > "$OUT/rows_sgdisk.txt"
sed -n 's/^P \([0-9]*\) \([0-9]*\) \([0-9]*\) [^ ]* [^ ]* [^ ]* \(.*\)$/\1 \2 \3 \4/p' "$OUT/gpt_show.txt" > "$OUT/rows_klimt.txt"
if [ -s "$OUT/rows_klimt.txt" ] && cmp -s "$OUT/rows_sgdisk.txt" "$OUT/rows_klimt.txt"; then
  log "  sgdisk 1.0.10 and klimt_gpt agree on all $(wc -l < "$OUT/rows_klimt.txt") partitions (number, first, last, name)"
else
  block "sgdisk and klimt_gpt read the table differently (see rows_*.txt)"
fi
$SG -b "$OUT/${DISK}_sgdisk.gptbak" $DEV > /dev/null 2>&1 || block "sgdisk backup of the GPT failed"

# ---------------- build the new GPT into plan files (never the disk)
mkdir -p "$OUT/gptplan"
"$GT" plan $DEV "$OUT/gptplan" $N3 shrink:$UN:$NUE add:$N1:$ES:$EE:EF00:klimt_esp add:$N2:$MS:$ME:0C01:klimt_msr \
  add:$N3:$WS:$WE:0700:klimt_win > "$OUT/gpt_plan.txt" 2>&1
grep -q '^PLAN OK$' "$OUT/gpt_plan.txt" || block "klimt_gpt could not plan the new GPT: $(grep '^ERROR' "$OUT/gpt_plan.txt" | head -n 1)"
"$GT" showfiles "$OUT/gptplan/new_primary.bin" "$OUT/gptplan/new_backup.bin" $TOT > "$OUT/gpt_new.txt" 2>&1
grep -q '^VERIFY OK$' "$OUT/gpt_new.txt" || block "the planned GPT does not verify (see gpt_new.txt)"
cmp -s "$OUT/gptplan/old_primary.bin" "$OUT/gpt_primary.bin" && cmp -s "$OUT/gptplan/old_backup.bin" "$OUT/gpt_backup.bin" ||
  block "the plan was made from a different GPT than the one just saved"
grep '^H ' "$OUT/gpt_new.txt" | sed 's/^/new: /' >> "$R"
for chk in "$UN $US $NUE $TYPE userdata" "$N1 $ES $EE C12A7328-F81F-11D2-BA4B-00A0C93EC93B klimt_esp" \
           "$N2 $MS $ME E3C9E316-0B5C-4DB8-817D-F92DF00215AE klimt_msr" "$N3 $WS $WE EBD0A0A2-B9E5-4433-87C0-68B6B72699C7 klimt_win"; do
  set -- $chk
  got=$(erow $1 "$OUT/gpt_new.txt")
  set -- $got
  want=$(echo "$chk" | cut -d' ' -f2-)
  [ "$1 $2 $3 $6" = "$want" ] && log "  new #$(echo "$chk" | cut -d' ' -f1): $got" || block "new entry is '$got', expected '$want'"
done
[ "$(erow $UN "$OUT/gpt_new.txt" | cut -d' ' -f4-)" = "$UGUID $ATTR $NAME" ] || block "userdata keeps neither its unique GUID nor attributes"
grep '^P ' "$OUT/gpt_show.txt" | grep -v "^P $UN " > "$OUT/others_before.txt"
grep '^P ' "$OUT/gpt_new.txt" | grep -v -E "^P ($UN|$N1|$N2|$N3) " > "$OUT/others_after.txt"
cmp -s "$OUT/others_before.txt" "$OUT/others_after.txt" && log "  the other $(wc -l < "$OUT/others_before.txt") partitions are byte-identical in the plan" || block "the plan changes other partitions (see others_*.txt)"
hdrx() { grep "^H $1 " "$2" | sed 's/ count [0-9]* / /; s/ hcrc [0-9A-F]* acrc [0-9A-F]*$//'; }
for w in primary backup; do
  [ "$(hdrx $w "$OUT/gpt_show.txt")" = "$(hdrx $w "$OUT/gpt_new.txt")" ] || block "the $w header changes more than the entry count and CRCs"
done
grep -q "^H primary .* count $N3 esz 128 " "$OUT/gpt_new.txt" || block "the new table does not have $N3 entries of 128 bytes"
NP=$(sha256sum < "$OUT/gptplan/new_primary.bin" | cut -c1-64); NBK=$(sha256sum < "$OUT/gptplan/new_backup.bin" | cut -c1-64)

dd if=$DEV bs=4096 count=$((PEND + 1)) 2>/dev/null > "$OUT/h.tmp"; dd if=$DEV bs=4096 skip=$BST count=$((BEND - BST + 1)) 2>/dev/null >> "$OUT/h.tmp"
H2=$(sha256sum < "$OUT/h.tmp" | cut -c1-64); rm -f "$OUT/h.tmp"
[ "$H1" = "$H2" ] && log "on-disk GPT unchanged by the preflight (sha256 ${H1%${H1#????????????????}})" || block "the on-disk GPT changed during the preflight?!"

cat > "$OUT/plan.env" <<EOF
DISK=$DISK
DEV=$DEV
TOT=$TOT
UN=$UN
US=$US
UL=$UL
NUE=$NUE
NUL=$NUL
BC=$BC
NEWBLK=$NEWBLK
DDEV=$DDEV
N1=$N1
N2=$N2
N3=$N3
ES=$ES
EE=$EE
MS=$MS
ME=$ME
WS=$WS
WE=$WE
TYPE=$TYPE
UGUID=$UGUID
ATTR=$ATTR
PRI_LBAS=0-$PEND
BAK_LBAS=$BST-$BEND
GPT_SHA256=$H1
NEW_PRIMARY_SHA256=$NP
NEW_BACKUP_SHA256=$NBK
EOF
finish
