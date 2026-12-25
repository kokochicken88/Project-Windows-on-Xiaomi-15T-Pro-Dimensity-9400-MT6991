// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 Ko_KO_CHICKEN
/*
 * klimt_dattr v0.6 (2026-11-15) - WinPE (ARM64) disk attribute probe for the klimt UFS disk. ASCII, static CRT.
 * v0.6: "mdreg <disk#> <out.reg>" (read-only on the disk): for every GPT partition of the klimt UFS except klimt_win
 *   (C: of the installed Windows) and MSR, writes a UTF-16 .reg file that gives the partition a persistent volume
 *   name in the OFFLINE MountedDevices of the installed Windows (loaded as HKLM\KIN):
 *   "\??\Volume{<partition GUID>}" = "DMIO:ID:" + the 16 bytes of the partition GUID (the same unique-ID format
 *   Windows itself stored for C: and the Android letters). Mount Manager then treats those volumes as known volumes
 *   without a drive letter. The tool prints the klimt_win partition GUID so it can be compared with \DosDevices\C:.
 * v0.5: for the install stick (no Android round trips):
 *   "regions <disk#> <out.txt>" hashes (SHA-256, read-only) the protected LU 2 regions that wrcheck uses - GPT
 *   primary/backup, test block, the rest of the gap, flashinfo, userdata head/tail - and checks the ones that must
 *   never change against their known values from Android (klimt_wrcheck, see Regions()); "sha <file>" prints a file's
 *   SHA-256; "cmpfile <a> <b>" compares two text files line by line (RESULT SAME / DIFFERENT).
 * v0.4: after the first successful ESP write test, Android found the FAT32 on klimt_esp with an EMPTY root
 *   directory and the next PE boot found no klimt_done.tag: the file data reached the UFS but the FAT/directory
 *   metadata stayed in the Windows cache - diskpart "remove ... dismount" only removed the letter ("cannot be
 *   offlined"), and the phone was switched off with the power key. New "flush <L:>" (klimt_esp / klimt_win only):
 *   FlushFileBuffers on the volume, FSCTL_LOCK_VOLUME + FSCTL_DISMOUNT_VOLUME (a real dismount: the next access
 *   mounts again from the disk), then FlushFileBuffers on the disk and a SCSI SYNCHRONIZE CACHE(10) pass-through
 *   to the UFS (empties the device's volatile write cache), each with its result.
 * v0.3: v0.2 showed klimt_esp is an OFFLINE volume in WinPE (IOCTL_VOLUME_IS_OFFLINE: yes; reads fail with
 *   error 21 "device not ready"; mountmgr NoAutoMount keeps new volumes offline and diskpart refuses "online volume"
 *   on an ESP). New "online <L:>": IOCTL_VOLUME_ONLINE, only for klimt_esp or klimt_win (checked as for mkfat32,
 *   klimt_win = GPT basic data at 161412546560, length 103079215104). mkfat32 now brings the volume online first.
 * v0.2: "vol <L:>" (read-only volume report) and "mkfat32 <L:>" (FAT32 for klimt_esp written by this tool, the
 *   last fallback when diskpart format and format.com both fail). mkfat32 refuses unless ALL of these hold:
 *   the volume is a GPT partition with the ESP type at byte offset 160858898432 and length 536870912, on a disk
 *   whose product is HN8T171EJKX151 with 4096-byte sectors; the volume can be locked and dismounted; its first
 *   16 sectors are all zero (or start with an earlier FAT boot sector, OEM "KLIMTF32" or "MSDOS5.0", from this
 *   tool or from a format.com run that did not finish). It writes only the metadata
 *   (32 reserved + 2 x 128 FAT + 1 root sectors = 289 x 4 KB), reads all of it back and compares.
 *   klimt_dattr info  <disk#>   read-only: identity, bus type, VPD device IDs, unique ID, disk attributes,
 *                               IOCTL_DISK_IS_WRITABLE, partition table summary.
 *   klimt_dattr clear <disk#>   only if the disk is the SK hynix HN8T171EJKX151: clear OFFLINE + READ_ONLY with
 *                               IOCTL_DISK_SET_DISK_ATTRIBUTES, first Persist=FALSE, then (if still read-only)
 *                               Persist=TRUE, printing the exact Win32 error of every call. Writes NO sectors.
 *   klimt_dattr vol <L:> / online <L:> / flush <L:> / mkfat32 <L:>  (see v0.2 - v0.4 above)
 *   klimt_dattr regions <disk#> <out.txt> / sha <file> / cmpfile <a> <b>  (v0.5)
 * Exit code: 0 = disk is writable at the end (attributes without READ_ONLY and IS_WRITABLE ok), 1 = still read-only
 * or a query failed, 2 = usage / cannot open / wrong disk for "clear".
 */
#include <windows.h>
#include <winioctl.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "klimt_fat32_v0_1.h"
#include <ntddscsi.h>
#include <bcrypt.h>
#pragma comment(lib, "bcrypt.lib")

#ifndef IOCTL_DISK_GET_DISK_ATTRIBUTES          /* only for non-Microsoft headers (the EWDK SDK has all of these) */
#define IOCTL_DISK_GET_DISK_ATTRIBUTES      CTL_CODE(IOCTL_DISK_BASE, 0x003c, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_DISK_SET_DISK_ATTRIBUTES      CTL_CODE(IOCTL_DISK_BASE, 0x003d, METHOD_BUFFERED, FILE_READ_ACCESS | FILE_WRITE_ACCESS)
#define DISK_ATTRIBUTE_OFFLINE              0x0000000000000001
#define DISK_ATTRIBUTE_READ_ONLY            0x0000000000000002
typedef struct _GET_DISK_ATTRIBUTES { DWORD Version; DWORD Reserved1; DWORDLONG Attributes; } GET_DISK_ATTRIBUTES;
typedef struct _SET_DISK_ATTRIBUTES {
    DWORD Version; BOOLEAN Persist; BYTE Reserved1[3]; DWORDLONG Attributes; DWORDLONG AttributesMask; DWORD Reserved2[4];
} SET_DISK_ATTRIBUTES;
#endif
#ifndef IOCTL_VOLUME_IS_OFFLINE
#define IOCTL_VOLUME_IS_OFFLINE             CTL_CODE(IOCTL_VOLUME_BASE, 4, METHOD_BUFFERED, FILE_ANY_ACCESS)
#endif
#define KLIMT_ESP_OFF   160858898432ULL
#define KLIMT_ESP_LEN   536870912ULL
#define KLIMT_WIN_OFF   161412546560ULL
#define KLIMT_WIN_LEN   103079215104ULL

static void Err(const char *what, DWORD e)
{
    char msg[256];
    DWORD n = FormatMessageA(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL, e, 0, msg, sizeof(msg), NULL);
    while (n > 0 && (msg[n - 1] == '\r' || msg[n - 1] == '\n' || msg[n - 1] == ' ')) {
        msg[--n] = 0;
    }
    printf("  %-28s FAILED  error %lu (0x%08lX) %s\n", what, e, e, n ? msg : "");
}

static const char *BusName(int b)
{
    static const char *const N[] = { "Unknown", "Scsi", "Atapi", "Ata", "1394", "Ssa", "Fibre", "Usb", "RAID",
        "iScsi", "Sas", "Sata", "Sd", "Mmc", "Virtual", "FileBackedVirtual", "Spaces", "Nvme", "SCM", "Ufs" };
    return (b >= 0 && b < (int)(sizeof(N) / sizeof(N[0]))) ? N[b] : "?";
}

static void Hex(const BYTE *p, DWORD n)
{
    DWORD i;
    for (i = 0; i < n; i++) {
        printf("%02X", p[i]);
    }
}

static void Str(const BYTE *base, DWORD size, DWORD off, char *out, size_t cap)
{
    size_t k = 0;
    out[0] = 0;
    if (off == 0 || off >= size) {
        return;
    }
    while (off + k < size && base[off + k] != 0 && k + 1 < cap) {
        out[k] = (char)base[off + k];
        k++;
    }
    out[k] = 0;
    while (k > 0 && out[k - 1] == ' ') {
        out[--k] = 0;
    }
}

static BOOL QueryProp(HANDLE h, int id, BYTE *buf, DWORD cap, DWORD *got)
{
    STORAGE_PROPERTY_QUERY q;
    ZeroMemory(&q, sizeof(q));
    q.PropertyId = (STORAGE_PROPERTY_ID)id;
    q.QueryType = PropertyStandardQuery;
    ZeroMemory(buf, cap);
    return DeviceIoControl(h, IOCTL_STORAGE_QUERY_PROPERTY, &q, sizeof(q), buf, cap, got, NULL);
}

/* returns 1 if the product is the klimt UFS */
static int Identity(HANDLE h)
{
    static BYTE buf[4096];
    DWORD got = 0, i;
    char ven[64], prod[64], rev[32], ser[128];
    int isKlimt = 0;

    if (QueryProp(h, StorageDeviceProperty, buf, sizeof(buf), &got)) {
        STORAGE_DEVICE_DESCRIPTOR *d = (STORAGE_DEVICE_DESCRIPTOR *)buf;
        Str(buf, got, d->VendorIdOffset, ven, sizeof(ven));
        Str(buf, got, d->ProductIdOffset, prod, sizeof(prod));
        Str(buf, got, d->ProductRevisionOffset, rev, sizeof(rev));
        Str(buf, got, d->SerialNumberOffset, ser, sizeof(ser));
        printf("  device           vendor '%s' product '%s' rev '%s'\n", ven, prod, rev);
        printf("  serial (VPD 80h) '%s'%s\n", ser, ser[0] ? "" : "  <- none");
        printf("  bus type         %d (%s)  removable %d  cmdqueue %d  devtype 0x%02X\n", (int)d->BusType,
               BusName((int)d->BusType), d->RemovableMedia, d->CommandQueueing, d->DeviceType);
        isKlimt = strstr(prod, "HN8T171EJKX151") != NULL;
    } else {
        Err("StorageDeviceProperty", GetLastError());
    }
    if (QueryProp(h, StorageDeviceIdProperty, buf, sizeof(buf), &got)) {
        STORAGE_DEVICE_ID_DESCRIPTOR *d = (STORAGE_DEVICE_ID_DESCRIPTOR *)buf;
        BYTE *p = d->Identifiers;
        printf("  VPD 83h IDs      %lu identifier(s)%s\n", d->NumberOfIdentifiers, d->NumberOfIdentifiers ? "" : "  <- none");
        for (i = 0; i < d->NumberOfIdentifiers && i < 8 && p + sizeof(STORAGE_IDENTIFIER) <= buf + got; i++) {
            STORAGE_IDENTIFIER *s = (STORAGE_IDENTIFIER *)p;
            DWORD n = s->IdentifierSize;
            printf("    #%lu codeset %d type %d assoc %d len %u: ", i, (int)s->CodeSet, (int)s->Type, (int)s->Association, s->IdentifierSize);
            if (s->Identifier + n > buf + got) {
                n = (DWORD)(buf + got - s->Identifier);
            }
            if (s->CodeSet == StorageIdCodeSetAscii) {
                printf("'%.*s'\n", (int)n, (const char *)s->Identifier);
            } else {
                Hex(s->Identifier, n);
                printf("\n");
            }
            if (s->NextOffset == 0) {
                break;
            }
            p += s->NextOffset;
        }
    } else {
        Err("StorageDeviceIdProperty", GetLastError());
    }
    if (QueryProp(h, 3 /* StorageDeviceUniqueIdProperty */, buf, sizeof(buf), &got)) {
        printf("  unique ID        %lu bytes: ", got);
        Hex(buf, got > 48 ? 48 : got);
        printf("%s\n", got > 48 ? "..." : "");
    } else {
        Err("StorageDeviceUniqueIdProperty", GetLastError());
    }
    return isKlimt;
}

/* returns 1 if read-only attribute set, 0 if not, -1 on failure */
static int Attr(HANDLE h, const char *tag)
{
    GET_DISK_ATTRIBUTES a;
    DWORD got = 0;
    ZeroMemory(&a, sizeof(a));
    if (!DeviceIoControl(h, IOCTL_DISK_GET_DISK_ATTRIBUTES, NULL, 0, &a, sizeof(a), &got, NULL)) {
        Err("GET_DISK_ATTRIBUTES", GetLastError());
        return -1;
    }
    printf("  attributes %-6s 0x%016llX  offline %d  read-only %d\n", tag, (unsigned long long)a.Attributes,
           (a.Attributes & DISK_ATTRIBUTE_OFFLINE) ? 1 : 0, (a.Attributes & DISK_ATTRIBUTE_READ_ONLY) ? 1 : 0);
    return (a.Attributes & DISK_ATTRIBUTE_READ_ONLY) ? 1 : 0;
}

static int Writable(HANDLE h, const char *tag)
{
    DWORD got = 0;
    if (DeviceIoControl(h, IOCTL_DISK_IS_WRITABLE, NULL, 0, NULL, 0, &got, NULL)) {
        printf("  IS_WRITABLE %-5s yes\n", tag);
        return 1;
    }
    {
        char w[40];
        sprintf_s(w, sizeof(w), "IS_WRITABLE %s", tag);
        Err(w, GetLastError());
    }
    return 0;
}

static void Layout(HANDLE h)
{
    DWORD cap = sizeof(DRIVE_LAYOUT_INFORMATION_EX) + 256 * sizeof(PARTITION_INFORMATION_EX), got = 0;
    DRIVE_LAYOUT_INFORMATION_EX *l = (DRIVE_LAYOUT_INFORMATION_EX *)calloc(1, cap);
    GUID g;
    if (l == NULL) {
        return;
    }
    if (DeviceIoControl(h, IOCTL_DISK_GET_DRIVE_LAYOUT_EX, NULL, 0, l, cap, &got, NULL)) {
        g = l->Gpt.DiskId;
        printf("  layout           style %lu (1=GPT)  partitions %lu  disk GUID %08lX-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X\n",
               l->PartitionStyle, l->PartitionCount, g.Data1, g.Data2, g.Data3, g.Data4[0], g.Data4[1], g.Data4[2],
               g.Data4[3], g.Data4[4], g.Data4[5], g.Data4[6], g.Data4[7]);
    } else {
        Err("GET_DRIVE_LAYOUT_EX", GetLastError());
    }
    free(l);
}

static BOOL SetAttr(HANDLE h, BOOLEAN persist, DWORDLONG mask)
{
    SET_DISK_ATTRIBUTES s;
    DWORD got = 0;
    char w[48];
    ZeroMemory(&s, sizeof(s));
    s.Version = sizeof(s);
    s.Persist = persist;
    s.AttributesMask = mask;
    s.Attributes = 0;
    if (DeviceIoControl(h, IOCTL_DISK_SET_DISK_ATTRIBUTES, &s, sizeof(s), NULL, 0, &got, NULL)) {
        printf("  SET_DISK_ATTRIBUTES clear mask 0x%llX persist %d: OK\n", (unsigned long long)mask, persist);
        return TRUE;
    }
    sprintf_s(w, sizeof(w), "SET clear 0x%llX persist %d", (unsigned long long)mask, persist);
    Err(w, GetLastError());
    return FALSE;
}

static const GUID EspType = { 0xC12A7328, 0xF81F, 0x11D2, { 0xBA, 0x4B, 0x00, 0xA0, 0xC9, 0x3E, 0xC9, 0x3B } };
static const GUID BasicType = { 0xEBD0A0A2, 0xB9E5, 0x4433, { 0x87, 0xC0, 0x68, 0xB6, 0xB7, 0x26, 0x99, 0xC7 } };

static const GUID MsrType = { 0xE3C9E316, 0x0B5C, 0x4DB8, { 0x81, 0x7D, 0xF9, 0x2D, 0xF0, 0x02, 0x15, 0xAE } };

static void PutW(FILE *f, const char *a)
{
    while (*a) { fputc((unsigned char)*a, f); fputc(0, f); a++; }
}

/* v0.6: MountedDevices .reg for every partition except klimt_win and MSR. 0 = ok, 1 = failed, 2 = wrong disk. */
static int MdReg(int disk, const char *out)
{
    char path[64], line[512], gs[40];
    HANDLE h;
    DWORD cap = sizeof(DRIVE_LAYOUT_INFORMATION_EX) + 256 * sizeof(PARTITION_INFORMATION_EX), got = 0, i;
    DRIVE_LAYOUT_INFORMATION_EX *l;
    FILE *f = NULL;
    int n = 0, esp = 0, win = 0, j;

    sprintf_s(path, sizeof(path), "\\\\.\\PhysicalDrive%d", disk);
    h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) { Err("open read-only", GetLastError()); return 2; }
    if (!Identity(h)) { printf("  REFUSED: not the klimt UFS (HN8T171EJKX151)\n"); CloseHandle(h); return 2; }
    l = (DRIVE_LAYOUT_INFORMATION_EX *)calloc(1, cap);
    if (l == NULL) { CloseHandle(h); return 1; }
    if (!DeviceIoControl(h, IOCTL_DISK_GET_DRIVE_LAYOUT_EX, NULL, 0, l, cap, &got, NULL)) {
        Err("GET_DRIVE_LAYOUT_EX", GetLastError()); free(l); CloseHandle(h); return 1;
    }
    CloseHandle(h);
    if (l->PartitionStyle != PARTITION_STYLE_GPT || l->PartitionCount < 100) {
        printf("  REFUSED: layout style %lu with %lu partitions (need GPT, 100)\n", l->PartitionStyle, l->PartitionCount);
        free(l); return 1;
    }
    if (fopen_s(&f, out, "wb") != 0 || f == NULL) { printf("  cannot create %s\n", out); free(l); return 1; }
    fputc(0xFF, f); fputc(0xFE, f);
    PutW(f, "Windows Registry Editor Version 5.00\r\n\r\n[HKEY_LOCAL_MACHINE\\KIN\\MountedDevices]\r\n");
    for (i = 0; i < l->PartitionCount; i++) {
        PARTITION_INFORMATION_EX *p = &l->PartitionEntry[i];
        GUID g = p->Gpt.PartitionId;
        const BYTE *b = (const BYTE *)&g;
        static const GUID Zero = { 0 };
        if (p->PartitionStyle != PARTITION_STYLE_GPT || p->PartitionLength.QuadPart == 0 || memcmp(&g, &Zero, sizeof(GUID)) == 0) continue;
        sprintf_s(gs, sizeof(gs), "%08lx-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x", g.Data1, g.Data2, g.Data3,
                  g.Data4[0], g.Data4[1], g.Data4[2], g.Data4[3], g.Data4[4], g.Data4[5], g.Data4[6], g.Data4[7]);
        if ((ULONGLONG)p->StartingOffset.QuadPart == KLIMT_WIN_OFF) {
            printf("  klimt_win        partition %lu  GUID {%s}  C: data DMIO:ID:", p->PartitionNumber, gs);
            for (j = 0; j < 16; j++) printf("%02X", b[j]);
            printf("  (skipped: C: keeps its letter)\n");
            win = 1;
            continue;
        }
        if (memcmp(&p->Gpt.PartitionType, &MsrType, sizeof(GUID)) == 0) continue;      /* MSR is never a volume */
        if (memcmp(&p->Gpt.PartitionType, &EspType, sizeof(GUID)) == 0 && (ULONGLONG)p->StartingOffset.QuadPart == KLIMT_ESP_OFF) esp = 1;
        sprintf_s(line, sizeof(line), "\"\\\\??\\\\Volume{%s}\"=hex:44,4d,49,4f,3a,49,44,3a", gs);
        PutW(f, line);
        for (j = 0; j < 16; j++) { sprintf_s(line, sizeof(line), ",%02x", b[j]); PutW(f, line); }
        PutW(f, "\r\n");
        n++;
    }
    PutW(f, "\r\n");
    fclose(f);
    free(l);
    printf("  entries          %d (klimt_esp included: %s, klimt_win found: %s)\n", n, esp ? "yes" : "NO", win ? "yes" : "NO");
    if (!win || !esp || n < 90) { printf("RESULT MDREG INCOMPLETE\n"); return 1; }
    printf("RESULT MDREG OK\n");
    return 0;
}

static HANDLE OpenVol(const char *arg, BOOL write)
{
    char p[16];
    HANDLE h;
    if (arg[0] == 0 || (arg[1] != 0 && !(arg[1] == ':' && arg[2] == 0))) {
        printf("  bad volume '%s' (use a drive letter such as S:)\n", arg);
        return INVALID_HANDLE_VALUE;
    }
    sprintf_s(p, sizeof(p), "\\\\.\\%c:", arg[0]);
    h = CreateFileA(p, GENERIC_READ | (write ? GENERIC_WRITE : 0), FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING,
                    write ? (FILE_FLAG_NO_BUFFERING | FILE_FLAG_WRITE_THROUGH) : 0, NULL);
    if (h == INVALID_HANDLE_VALUE) Err(write ? "open volume read+write" : "open volume", GetLastError());
    return h;
}

/* Prints the volume facts. Returns 1 = exactly klimt_esp, 2 = exactly klimt_win (both on the klimt UFS), 0 otherwise. */
static int VolReport(HANDLE v, DWORD *bps)
{
    PARTITION_INFORMATION_EX pi;
    VOLUME_DISK_EXTENTS ext;
    GET_LENGTH_INFORMATION len;
    BYTE geo[256];
    DWORD got = 0;
    BOOL off = FALSE;
    int ok = 1, isKlimt = 0, kind = 0;
    char dp[64];
    HANDLE d;

    *bps = 0;
    ZeroMemory(&pi, sizeof(pi));
    if (DeviceIoControl(v, IOCTL_DISK_GET_PARTITION_INFO_EX, NULL, 0, &pi, sizeof(pi), &got, NULL)) {
        printf("  partition        style %d  number %lu  offset %llu  length %llu\n", (int)pi.PartitionStyle,
               pi.PartitionNumber, (unsigned long long)pi.StartingOffset.QuadPart, (unsigned long long)pi.PartitionLength.QuadPart);
        if (pi.PartitionStyle == PARTITION_STYLE_GPT) {
            GUID t = pi.Gpt.PartitionType;
            printf("  GPT type         %08lX-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X  attributes 0x%016llX  name '%ls'\n",
                   t.Data1, t.Data2, t.Data3, t.Data4[0], t.Data4[1], t.Data4[2], t.Data4[3], t.Data4[4], t.Data4[5],
                   t.Data4[6], t.Data4[7], (unsigned long long)pi.Gpt.Attributes, pi.Gpt.Name);
            if (memcmp(&t, &EspType, sizeof(GUID)) == 0 && (ULONGLONG)pi.StartingOffset.QuadPart == KLIMT_ESP_OFF &&
                (ULONGLONG)pi.PartitionLength.QuadPart == KLIMT_ESP_LEN) {
                kind = 1;
            } else if (memcmp(&t, &BasicType, sizeof(GUID)) == 0 && (ULONGLONG)pi.StartingOffset.QuadPart == KLIMT_WIN_OFF &&
                       (ULONGLONG)pi.PartitionLength.QuadPart == KLIMT_WIN_LEN) {
                kind = 2;
            } else {
                ok = 0;
            }
        } else {
            ok = 0;
        }
    } else {
        Err("GET_PARTITION_INFO_EX", GetLastError());
        ok = 0;
    }
    if (DeviceIoControl(v, IOCTL_DISK_GET_LENGTH_INFO, NULL, 0, &len, sizeof(len), &got, NULL)) {
        printf("  length info      %llu\n", (unsigned long long)len.Length.QuadPart);
    } else {
        Err("GET_LENGTH_INFO", GetLastError());
    }
    if (DeviceIoControl(v, IOCTL_DISK_GET_DRIVE_GEOMETRY_EX, NULL, 0, geo, sizeof(geo), &got, NULL)) {
        DISK_GEOMETRY_EX *g = (DISK_GEOMETRY_EX *)geo;
        *bps = g->Geometry.BytesPerSector;
        printf("  geometry         %lu bytes/sector  disk size %llu\n", g->Geometry.BytesPerSector, (unsigned long long)g->DiskSize.QuadPart);
    } else {
        Err("GET_DRIVE_GEOMETRY_EX", GetLastError());
        ok = 0;
    }
    if (DeviceIoControl(v, IOCTL_VOLUME_IS_OFFLINE, NULL, 0, NULL, 0, &got, NULL)) {
        off = TRUE;
    }
    printf("  volume offline   %s\n", off ? "YES" : "no");
    {
        WCHAR fs[32], lab[64];
        DWORD ser = 0, ml = 0, fl = 0;
        if (GetVolumeInformationByHandleW(v, lab, 64, &ser, &ml, &fl, fs, 32)) {
            printf("  file system      '%ls'  label '%ls'  serial %08lX\n", fs, lab, ser);
        } else {
            Err("file system", GetLastError());
        }
    }
    ZeroMemory(&ext, sizeof(ext));
    if (DeviceIoControl(v, IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS, NULL, 0, &ext, sizeof(ext), &got, NULL) && ext.NumberOfDiskExtents == 1) {
        printf("  disk extent      disk %lu  offset %llu  length %llu\n", ext.Extents[0].DiskNumber,
               (unsigned long long)ext.Extents[0].StartingOffset.QuadPart, (unsigned long long)ext.Extents[0].ExtentLength.QuadPart);
        sprintf_s(dp, sizeof(dp), "\\\\.\\PhysicalDrive%lu", ext.Extents[0].DiskNumber);
        d = CreateFileA(dp, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
        if (d != INVALID_HANDLE_VALUE) {
            isKlimt = Identity(d);
            CloseHandle(d);
        } else {
            Err("open its disk", GetLastError());
        }
        if ((ULONGLONG)ext.Extents[0].StartingOffset.QuadPart != (kind == 2 ? KLIMT_WIN_OFF : KLIMT_ESP_OFF)) ok = 0;
    } else {
        Err("GET_VOLUME_DISK_EXTENTS", GetLastError());
        ok = 0;
    }
    if (!isKlimt || *bps != 4096 || kind == 0) ok = 0;
    printf("  klimt volume     %s\n", !ok ? "NO" : (kind == 1 ? "klimt_esp" : "klimt_win"));
    return ok ? kind : 0;
}

static BOOL IsOff(HANDLE v)
{
    DWORD got = 0;
    return DeviceIoControl(v, IOCTL_VOLUME_IS_OFFLINE, NULL, 0, NULL, 0, &got, NULL);
}

/* v0.3: bring the (already checked) volume online. 1 = online at the end. */
static int VolOnline(HANDLE v)
{
    DWORD got = 0;
    if (!IsOff(v)) {
        printf("  volume online    already online\n");
        return 1;
    }
    if (DeviceIoControl(v, IOCTL_VOLUME_ONLINE, NULL, 0, NULL, 0, &got, NULL)) {
        printf("  IOCTL_VOLUME_ONLINE OK\n");
    } else {
        Err("IOCTL_VOLUME_ONLINE", GetLastError());
    }
    printf("  volume offline   %s (after)\n", IsOff(v) ? "YES" : "no");
    return IsOff(v) ? 0 : 1;
}

typedef struct {
    SCSI_PASS_THROUGH spt;
    UCHAR sense[32];
} KSPT;

/* v0.4: SCSI SYNCHRONIZE CACHE(10) to the whole LU through the normal Storport path. 1 = GOOD. */
static int SyncCache(HANDLE d)
{
    KSPT p;
    DWORD got = 0;
    ZeroMemory(&p, sizeof(p));
    p.spt.Length = sizeof(SCSI_PASS_THROUGH);
    p.spt.CdbLength = 10;
    p.spt.SenseInfoLength = 32;
    p.spt.SenseInfoOffset = (ULONG)FIELD_OFFSET(KSPT, sense);
    p.spt.DataIn = SCSI_IOCTL_DATA_UNSPECIFIED;
    p.spt.TimeOutValue = 60;
    p.spt.Cdb[0] = 0x35;
    if (!DeviceIoControl(d, IOCTL_SCSI_PASS_THROUGH, &p, sizeof(p), &p, sizeof(p), &got, NULL)) {
        Err("SYNCHRONIZE CACHE pass-through", GetLastError());
        return 0;
    }
    printf("  SYNCHRONIZE CACHE scsi status 0x%02X%s\n", p.spt.ScsiStatus, p.spt.ScsiStatus ? "  (not GOOD)" : "  GOOD");
    if (p.spt.ScsiStatus != 0) {
        printf("    sense key %X asc %02X ascq %02X\n", p.sense[2] & 15, p.sense[12], p.sense[13]);
    }
    return p.spt.ScsiStatus == 0;
}

/* v0.4: flush + real dismount of the volume, then flush the disk and its write cache. 0 = everything OK. */
static int Flush(const char *arg)
{
    HANDLE v, d;
    VOLUME_DISK_EXTENTS ext;
    DWORD bps = 0, got = 0, disk;
    char dp[64];
    int bad = 0;

    v = OpenVol(arg, TRUE);
    if (v == INVALID_HANDLE_VALUE) return 2;
    if (VolReport(v, &bps) == 0) {
        printf("  REFUSED: not klimt_esp / klimt_win on the klimt UFS\n");
        CloseHandle(v);
        return 2;
    }
    ZeroMemory(&ext, sizeof(ext));
    if (!DeviceIoControl(v, IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS, NULL, 0, &ext, sizeof(ext), &got, NULL)) {
        Err("GET_VOLUME_DISK_EXTENTS", GetLastError());
        CloseHandle(v);
        return 2;
    }
    disk = ext.Extents[0].DiskNumber;
    if (FlushFileBuffers(v)) printf("  volume FlushFileBuffers OK\n"); else { Err("volume FlushFileBuffers", GetLastError()); bad = 1; }
    if (DeviceIoControl(v, FSCTL_LOCK_VOLUME, NULL, 0, NULL, 0, &got, NULL)) {
        printf("  FSCTL_LOCK_VOLUME OK\n");
    } else {
        Err("FSCTL_LOCK_VOLUME", GetLastError());
        bad = 1;
    }
    if (DeviceIoControl(v, FSCTL_DISMOUNT_VOLUME, NULL, 0, NULL, 0, &got, NULL)) {
        printf("  FSCTL_DISMOUNT_VOLUME OK (next access mounts from the disk)\n");
    } else {
        Err("FSCTL_DISMOUNT_VOLUME", GetLastError());
        bad = 1;
    }
    (void)DeviceIoControl(v, FSCTL_UNLOCK_VOLUME, NULL, 0, NULL, 0, &got, NULL);
    CloseHandle(v);
    sprintf_s(dp, sizeof(dp), "\\\\.\\PhysicalDrive%lu", disk);
    d = CreateFileA(dp, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (d == INVALID_HANDLE_VALUE) {
        Err("open disk", GetLastError());
        return 1;
    }
    if (FlushFileBuffers(d)) printf("  disk FlushFileBuffers OK\n"); else { Err("disk FlushFileBuffers", GetLastError()); bad = 1; }
    if (!SyncCache(d)) bad = 1;
    CloseHandle(d);
    printf("RESULT %s\n", bad ? "FLUSH INCOMPLETE" : "FLUSHED");
    return bad;
}

static BYTE *AllocIo(DWORD n)
{
    return (BYTE *)VirtualAlloc(NULL, n, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
}

static int MkFat32(const char *arg)
{
    HANDLE v;
    DWORD bps = 0, got = 0, i, n, chunk = 16, k;
    KFAT_GEOM g;
    BYTE *w, *r;
    LARGE_INTEGER pos;
    int rc = 1;

    v = OpenVol(arg, TRUE);
    if (v == INVALID_HANDLE_VALUE) return 2;
    if (VolReport(v, &bps) != 1) {
        printf("  REFUSED: %s is not klimt_esp on the klimt UFS - nothing written\n", arg);
        CloseHandle(v);
        return 2;
    }
    if (!VolOnline(v)) {
        printf("  REFUSED: the volume stays offline - nothing written\n");
        CloseHandle(v);
        return 2;
    }
    if (KfGeom(&g, bps, (unsigned int)(KLIMT_ESP_LEN / bps), (unsigned int)(KLIMT_ESP_OFF / bps), GetTickCount() ^ 0x4B465332u) != 0) {
        printf("  REFUSED: FAT32 geometry failed\n");
        CloseHandle(v);
        return 2;
    }
    n = KfMetaSectors(&g);
    printf("  FAT32 plan       %u sectors, %u reserved, FAT %u sectors x 2, %u clusters, metadata %lu sectors\n",
           g.Tot, g.Rsv, g.FatSz, g.Clusters, n);
    (void)DeviceIoControl(v, FSCTL_ALLOW_EXTENDED_DASD_IO, NULL, 0, NULL, 0, &got, NULL);
    if (!DeviceIoControl(v, FSCTL_LOCK_VOLUME, NULL, 0, NULL, 0, &got, NULL)) {
        Err("FSCTL_LOCK_VOLUME", GetLastError());
        printf("  REFUSED: cannot lock the volume - nothing written\n");
        CloseHandle(v);
        return 2;
    }
    if (!DeviceIoControl(v, FSCTL_DISMOUNT_VOLUME, NULL, 0, NULL, 0, &got, NULL)) Err("FSCTL_DISMOUNT_VOLUME", GetLastError());
    w = AllocIo(chunk * bps);
    r = AllocIo(chunk * bps);
    if (w == NULL || r == NULL) {
        printf("  out of memory\n");
        CloseHandle(v);
        return 2;
    }
    /* the volume must be blank (or our own earlier FAT32) */
    pos.QuadPart = 0;
    if (!SetFilePointerEx(v, pos, NULL, FILE_BEGIN) || !ReadFile(v, r, chunk * bps, &got, NULL) || got != chunk * bps) {
        Err("read first sectors", GetLastError());
        goto out;
    }
    for (k = 0; k < chunk * bps && r[k] == 0; k++) {
    }
    if (k != chunk * bps && memcmp(r + 3, "KLIMTF32", 8) != 0 && memcmp(r + 3, "MSDOS5.0", 8) != 0) {
        printf("  REFUSED: the first %lu sectors are not empty (byte %lu = 0x%02X) and not an earlier klimt FAT32 - nothing written\n",
               chunk, k, r[k]);
        rc = 2;
        goto out;
    }
    printf("  first %lu sectors: %s\n", chunk, k == chunk * bps ? "all zero" : "an earlier (failed) FAT32 boot sector - rewriting");
    for (i = 0; i < n; i += chunk) {
        DWORD c = (n - i < chunk) ? n - i : chunk, j;
        for (j = 0; j < c; j++) KfSector(&g, i + j, w + j * bps);
        pos.QuadPart = (LONGLONG)i * bps;
        if (!SetFilePointerEx(v, pos, NULL, FILE_BEGIN) || !WriteFile(v, w, c * bps, &got, NULL) || got != c * bps) {
            Err("write metadata", GetLastError());
            printf("  at sector %lu\n", i);
            goto out;
        }
    }
    if (!FlushFileBuffers(v)) Err("flush", GetLastError());
    for (i = 0; i < n; i += chunk) {
        DWORD c = (n - i < chunk) ? n - i : chunk, j;
        for (j = 0; j < c; j++) KfSector(&g, i + j, w + j * bps);
        pos.QuadPart = (LONGLONG)i * bps;
        if (!SetFilePointerEx(v, pos, NULL, FILE_BEGIN) || !ReadFile(v, r, c * bps, &got, NULL) || got != c * bps) {
            Err("read back", GetLastError());
            goto out;
        }
        if (memcmp(w, r, c * bps) != 0) {
            printf("  READ-BACK MISMATCH in sectors %lu..%lu\n", i, i + c - 1);
            goto out;
        }
    }
    printf("  wrote and verified %lu metadata sectors\n", n);
    rc = 0;
out:
    (void)DeviceIoControl(v, FSCTL_UNLOCK_VOLUME, NULL, 0, NULL, 0, &got, NULL);
    CloseHandle(v);
    VirtualFree(w, 0, MEM_RELEASE);
    VirtualFree(r, 0, MEM_RELEASE);
    printf("RESULT %s\n", rc == 0 ? "FAT32 WRITTEN" : "FAILED");
    return rc;
}

/* ---- v0.5: SHA-256 (BCrypt), protected-region hashes, file hash, file compare ---- */
typedef struct { BCRYPT_ALG_HANDLE a; BCRYPT_HASH_HANDLE h; } KSHA;

static int ShaBegin(KSHA *k)
{
    k->a = NULL; k->h = NULL;
    if (BCryptOpenAlgorithmProvider(&k->a, BCRYPT_SHA256_ALGORITHM, NULL, 0) != 0) return 0;
    if (BCryptCreateHash(k->a, &k->h, NULL, 0, NULL, 0, 0) != 0) { BCryptCloseAlgorithmProvider(k->a, 0); return 0; }
    return 1;
}

static void ShaEnd(KSHA *k, char *hex)
{
    UCHAR d[32];
    int i;
    BCryptFinishHash(k->h, d, 32, 0);
    BCryptDestroyHash(k->h);
    BCryptCloseAlgorithmProvider(k->a, 0);
    for (i = 0; i < 32; i++) sprintf_s(hex + i * 2, 3, "%02x", d[i]);
}

/* SHA-256 of cnt 4 KiB blocks from lba. 1 = ok. */
static int HashBlocks(HANDLE d, ULONGLONG lba, DWORD cnt, BYTE *buf, char *hex)
{
    KSHA k;
    LARGE_INTEGER pos;
    DWORD got;
    if (!ShaBegin(&k)) { printf("  BCrypt SHA-256 not available\n"); return 0; }
    while (cnt) {
        DWORD n = cnt > 256 ? 256 : cnt;                    /* 1 MiB per read */
        pos.QuadPart = (LONGLONG)(lba * 4096ULL);
        if (!SetFilePointerEx(d, pos, NULL, FILE_BEGIN) || !ReadFile(d, buf, n * 4096, &got, NULL) || got != n * 4096) {
            Err("read disk", GetLastError());
            ShaEnd(&k, hex);
            return 0;
        }
        BCryptHashData(k.h, buf, n * 4096, 0);
        lba += n; cnt -= n;
    }
    ShaEnd(&k, hex);
    return 1;
}

/*
 * Expected SHA-256 of the regions that must never change. The three zero values are different on every phone: run
 * windows-install\android\klimt_wrcheck_v0_2.ps1 -Step Before in Android (after the new partition table and the disk GUID
 * are written) and copy the hashes it prints for gpt-primary, gpt-backup and flashinfo here, then build this tool.
 * With zeros the check fails and the installer refuses to write. testblock is the pattern KlimtUfs writes in its
 * self test. gap-rest is the hash of zero bytes; if klimt_wrcheck prints another value for it, use that one.
 */
static int Regions(int disk, const char *out)
{
    static const struct { const char *name; ULONGLONG lba; DWORD cnt; const char *known; } R[] = {
        { "gpt-primary",   0,          8,    "0000000000000000000000000000000000000000000000000000000000000000" },   /* PUT YOUR VALUE HERE */
        { "gpt-backup",    64577528,   8,    "0000000000000000000000000000000000000000000000000000000000000000" },   /* PUT YOUR VALUE HERE */
        { "testblock",     64573184,   1,    "ab0aaf2d44ef1fca1d11e620c3b107e75d5cea9c73035895d0f8849f99422701" },
        { "gap-rest",      64573185,   247,  "32c63b66fac8aad3cd363ad15eb2bb953531d6997709b9d81b162d3aa3b7a05d" },
        { "flashinfo",     64573432,   4096, "0000000000000000000000000000000000000000000000000000000000000000" },   /* PUT YOUR VALUE HERE */
        { "userdata-head", 3557152,    4096, NULL },
        { "userdata-tail", 39268096,   4096, NULL } };
    char path[64], hex[65];
    HANDLE d;
    BYTE *buf;
    FILE *f = NULL;
    int i, bad = 0, isKlimt;
    BYTE geo[256];
    DWORD got = 0;

    sprintf_s(path, sizeof(path), "\\\\.\\PhysicalDrive%d", disk);
    d = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, FILE_FLAG_NO_BUFFERING, NULL);
    if (d == INVALID_HANDLE_VALUE) { Err("open disk", GetLastError()); return 2; }
    isKlimt = Identity(d);
    if (!DeviceIoControl(d, IOCTL_DISK_GET_DRIVE_GEOMETRY_EX, NULL, 0, geo, sizeof(geo), &got, NULL) ||
        ((DISK_GEOMETRY_EX *)geo)->Geometry.BytesPerSector != 4096 ||
        (ULONGLONG)((DISK_GEOMETRY_EX *)geo)->DiskSize.QuadPart != 64577536ULL * 4096ULL || !isKlimt) {
        printf("  REFUSED: disk %d is not the klimt UFS LU 2 (HN8T171EJKX151, 4096 B, 64577536 blocks)\n", disk);
        CloseHandle(d);
        return 2;
    }
    buf = (BYTE *)VirtualAlloc(NULL, 1 << 20, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (buf == NULL || fopen_s(&f, out, "w") != 0 || f == NULL) {
        printf("  cannot allocate / create %s\n", out);
        CloseHandle(d);
        return 2;
    }
    for (i = 0; i < (int)(sizeof(R) / sizeof(R[0])); i++) {
        if (!HashBlocks(d, R[i].lba, R[i].cnt, buf, hex)) { bad++; continue; }
        fprintf(f, "%s %s\n", R[i].name, hex);
        if (R[i].known == NULL) {
            printf("  %-14s %s\n", R[i].name, hex);
        } else if (strcmp(hex, R[i].known) == 0) {
            printf("  %-14s %s  = Android value\n", R[i].name, hex);
        } else {
            printf("  %-14s %s  DIFFERS from the Android value %s\n", R[i].name, hex, R[i].known);
            bad++;
        }
    }
    fclose(f);
    VirtualFree(buf, 0, MEM_RELEASE);
    CloseHandle(d);
    printf("RESULT %s\n", bad ? "REGIONS NOT AS EXPECTED" : "REGIONS OK");
    return bad ? 1 : 0;
}

static int ShaFile(const char *p)
{
    HANDLE h = CreateFileA(p, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    KSHA k;
    BYTE *buf;
    DWORD got;
    char hex[65];
    if (h == INVALID_HANDLE_VALUE) { printf("MISSING %s\n", p); return 1; }
    buf = (BYTE *)VirtualAlloc(NULL, 1 << 20, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (buf == NULL || !ShaBegin(&k)) { CloseHandle(h); printf("ERROR %s\n", p); return 1; }
    while (ReadFile(h, buf, 1 << 20, &got, NULL) && got) BCryptHashData(k.h, buf, got, 0);
    ShaEnd(&k, hex);
    VirtualFree(buf, 0, MEM_RELEASE);
    CloseHandle(h);
    printf("%s  %s\n", hex, p);
    return 0;
}

static int CmpFile(const char *a, const char *b)
{
    FILE *fa = NULL, *fb = NULL;
    char la[1024], lb[1024];
    int line = 0, diff = 0;
    if (fopen_s(&fa, a, "r") != 0 || fa == NULL || fopen_s(&fb, b, "r") != 0 || fb == NULL) {
        printf("RESULT DIFFERENT (cannot open %s or %s)\n", a, b);
        if (fa) fclose(fa);
        return 1;
    }
    for (;;) {
        char *ra = fgets(la, sizeof(la), fa), *rb = fgets(lb, sizeof(lb), fb);
        line++;
        if (ra == NULL && rb == NULL) break;
        if (ra == NULL || rb == NULL || strcmp(la, lb) != 0) {
            diff++;
            printf("  line %d differs:\n    %s    %s", line, ra ? la : "(end)\n", rb ? lb : "(end)\n");
            if (ra == NULL || rb == NULL) break;
        }
    }
    fclose(fa); fclose(fb);
    printf("RESULT %s (%d line(s) compared)\n", diff ? "DIFFERENT" : "SAME", line - 1);
    return diff ? 1 : 0;
}

int main(int argc, char **argv)
{
    char path[64];
    HANDLE h;
    int disk, isKlimt, ro, wr, clear;
    DWORD got2 = 0;

    if (argc == 3 && strcmp(argv[1], "vol") == 0) {
        DWORD bps;
        HANDLE v;
        printf("klimt_dattr v0.6  vol %s\n", argv[2]);
        v = OpenVol(argv[2], FALSE);
        if (v == INVALID_HANDLE_VALUE) return 2;
        disk = VolReport(v, &bps);
        CloseHandle(v);
        return disk ? 0 : 1;
    }
    if (argc == 3 && strcmp(argv[1], "online") == 0) {
        DWORD bps;
        HANDLE v;
        int k;
        printf("klimt_dattr v0.6  online %s\n", argv[2]);
        v = OpenVol(argv[2], TRUE);
        if (v == INVALID_HANDLE_VALUE) return 2;
        if (VolReport(v, &bps) == 0) {
            printf("  REFUSED: not klimt_esp / klimt_win on the klimt UFS\n");
            CloseHandle(v);
            return 2;
        }
        k = VolOnline(v);
        CloseHandle(v);
        printf("RESULT %s\n", k ? "ONLINE" : "STILL OFFLINE");
        return k ? 0 : 1;
    }
    if (argc == 4 && strcmp(argv[1], "regions") == 0) {
        printf("klimt_dattr v0.6  regions %s\n", argv[2]);
        return Regions(atoi(argv[2]), argv[3]);
    }
    if (argc == 4 && strcmp(argv[1], "mdreg") == 0) {
        printf("klimt_dattr v0.6  mdreg %s\n", argv[2]);
        return MdReg(atoi(argv[2]), argv[3]);
    }
    if (argc == 3 && strcmp(argv[1], "sha") == 0) {
        return ShaFile(argv[2]);
    }
    if (argc == 4 && strcmp(argv[1], "cmpfile") == 0) {
        return CmpFile(argv[2], argv[3]);
    }
    if (argc == 3 && strcmp(argv[1], "flush") == 0) {
        printf("klimt_dattr v0.6  flush %s\n", argv[2]);
        return Flush(argv[2]);
    }
    if (argc == 3 && strcmp(argv[1], "mkfat32") == 0) {
        printf("klimt_dattr v0.6  mkfat32 %s\n", argv[2]);
        return MkFat32(argv[2]);
    }
    if (argc != 3 || (strcmp(argv[1], "info") != 0 && strcmp(argv[1], "clear") != 0)) {
        printf("usage: klimt_dattr info|clear <disk#>  |  vol|online|flush|mkfat32 <L:>  |  regions <disk#> <out>  |  mdreg <disk#> <out.reg>  |  sha <file>  |  cmpfile <a> <b>\n");
        return 2;
    }
    clear = strcmp(argv[1], "clear") == 0;
    disk = atoi(argv[2]);
    sprintf_s(path, sizeof(path), "\\\\.\\PhysicalDrive%d", disk);
    printf("klimt_dattr v0.6  %s %s\n", argv[1], path);
    h = CreateFileA(path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        Err("open read+write", GetLastError());
        h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
        if (h == INVALID_HANDLE_VALUE) {
            Err("open read-only", GetLastError());
            return 2;
        }
        printf("  (opened read-only)\n");
    }
    isKlimt = Identity(h);
    Layout(h);
    ro = Attr(h, "now");
    wr = Writable(h, "now");
    if (clear) {
        if (!isKlimt) {
            printf("  REFUSED: not the SK hynix HN8T171EJKX151 - attributes not touched\n");
            CloseHandle(h);
            return 2;
        }
        (void)SetAttr(h, FALSE, DISK_ATTRIBUTE_OFFLINE | DISK_ATTRIBUTE_READ_ONLY);
        ro = Attr(h, "after1");
        if (ro != 0) {
            (void)SetAttr(h, FALSE, DISK_ATTRIBUTE_READ_ONLY);
            (void)SetAttr(h, TRUE, DISK_ATTRIBUTE_READ_ONLY);
            ro = Attr(h, "after2");
        }
        if (DeviceIoControl(h, IOCTL_DISK_UPDATE_PROPERTIES, NULL, 0, NULL, 0, &got2, NULL)) {
            printf("  UPDATE_PROPERTIES OK\n");
        } else {
            Err("UPDATE_PROPERTIES", GetLastError());
        }
        wr = Writable(h, "end");
    }
    CloseHandle(h);
    printf("RESULT %s\n", (ro == 0 && wr) ? "WRITABLE" : "READ-ONLY");
    return (ro == 0 && wr) ? 0 : 1;
}
