#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Ko_KO_CHICKEN
# Rebuilds the three byte arrays that are embedded in the drivers and compares them with the C sources.
# Needs: gcc-aarch64-linux-gnu, acpica-tools, python3
set -e
D=$(cd "$(dirname "$0")" && pwd); P="$D/../../KlimtPkg/Drivers"; T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
X=${CROSS:-aarch64-linux-gnu-}
for n in refresh_v1_2 stub5; do
  ${X}as -o "$T/$n.o" "$D/$n.S"; ${X}ld -Ttext=0 -o "$T/$n.elf" "$T/$n.o"; ${X}objcopy -O binary "$T/$n.elf" "$T/$n.bin"
done
cp "$D/Dsdt_v0_11.asl" "$T/"; (cd "$T" && iasl -p dsdt Dsdt_v0_11.asl >iasl.log 2>&1) || { cat "$T/iasl.log"; exit 1; }
python3 - "$T" "$P" <<'P'
import re, struct, sys
t, p = sys.argv[1:]
def arr(f, name, width):
    s = open(p + '/' + f, encoding='utf-8').read()
    b = s[s.index(name + '[] = {'):]
    b = re.sub(r'//[^\n]*', '', b[:b.index('};')])
    v = [int(x, 16) for x in re.findall(r'0x([0-9A-Fa-f]{%d})\b' % (2 * width), b)]
    return struct.pack('<%d%s' % (len(v), {1: 'B', 4: 'I'}[width]), *v)
bad = 0
for f, name, w, out in (('KlimtGopDxe/KlimtGopDxe.c', 'mCrBlob', 4, 'refresh_v1_2.bin'),
                        ('KlimtPmProbeDxe/KlimtPmProbeDxe.c', 'mStub', 4, 'stub5.bin'),
                        ('KlimtAcpiDxe/KlimtAcpiDxe.c', 'mDsdtAml', 1, 'dsdt.aml')):
    a, b = arr(f, name, w), open(t + '/' + out, 'rb').read()
    same = a == b; bad += not same
    print('%-9s %4d bytes  %s' % (name, len(a), 'identical' if same else 'DIFFERENT (built %d bytes)' % len(b)))
sys.exit(bad != 0)
P
