// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 Ko_KO_CHICKEN
/*
 * klimt_fat32_v0_1.h (2026-11-14) - pure FAT32 metadata builder for klimt_dattr "mkfat32" (no OS calls, testable on
 * any host). Layout for the klimt ESP (131072 sectors x 4096 B): 32 reserved sectors (boot 0, FSInfo 1, backup boot 6,
 * backup FSInfo 7), 2 FATs, 1 sector per cluster, root directory = cluster 2 (one sector, volume label only).
 * Only the metadata region [0, FatMetaSectors) is written; the data area is left as it is.
 */
#ifndef KLIMT_FAT32_V0_1_H
#define KLIMT_FAT32_V0_1_H

typedef struct {
    unsigned int Bps;       /* bytes per sector */
    unsigned int Tot;       /* total sectors of the volume */
    unsigned int Hidden;    /* partition start, in sectors (BPB hidden sectors) */
    unsigned int Rsv;       /* reserved sectors */
    unsigned int FatSz;     /* sectors per FAT */
    unsigned int Clusters;  /* data clusters */
    unsigned int VolId;
} KFAT_GEOM;

#define KFAT_RSV        32u
#define KFAT_ROOTCLUS   2u

static void KfPut16(unsigned char *p, unsigned int v) { p[0] = (unsigned char)v; p[1] = (unsigned char)(v >> 8); }
static void KfPut32(unsigned char *p, unsigned int v)
{
    p[0] = (unsigned char)v; p[1] = (unsigned char)(v >> 8); p[2] = (unsigned char)(v >> 16); p[3] = (unsigned char)(v >> 24);
}

/* 0 = ok; 1 = bad sector size; 2 = too small/large for FAT32 */
static int KfGeom(KFAT_GEOM *g, unsigned int bps, unsigned int tot, unsigned int hidden, unsigned int volId)
{
    unsigned int per, need;

    if (bps != 512 && bps != 1024 && bps != 2048 && bps != 4096) return 1;
    g->Bps = bps; g->Tot = tot; g->Hidden = hidden; g->Rsv = KFAT_RSV; g->VolId = volId;
    per = bps / 4;                                     /* FAT entries per sector */
    if (tot < KFAT_RSV + 2 + 65525u) return 2;
    g->FatSz = (tot - KFAT_RSV + (per + 2) - 1) / (per + 2);   /* MS formula, 1 sector per cluster, 2 FATs */
    g->Clusters = tot - KFAT_RSV - 2 * g->FatSz;
    need = g->Clusters + 2;
    if (need > g->FatSz * per) return 2;
    if (g->Clusters < 65525u || g->Clusters > 0x0FFFFFF5u) return 2;
    return 0;
}

static unsigned int KfMetaSectors(const KFAT_GEOM *g) { return g->Rsv + 2 * g->FatSz + 1; }

static void KfBoot(const KFAT_GEOM *g, unsigned char *b)
{
    static const char oem[8] = { 'K', 'L', 'I', 'M', 'T', 'F', '3', '2' };
    static const char lab[11] = { 'K', 'L', 'I', 'M', 'T', 'E', 'S', 'P', ' ', ' ', ' ' };
    static const char fst[8] = { 'F', 'A', 'T', '3', '2', ' ', ' ', ' ' };
    unsigned int i;

    b[0] = 0xEB; b[1] = 0x58; b[2] = 0x90;
    for (i = 0; i < 8; i++) b[3 + i] = (unsigned char)oem[i];
    KfPut16(b + 11, g->Bps);
    b[13] = 1;                                         /* sectors per cluster */
    KfPut16(b + 14, g->Rsv);
    b[16] = 2;                                         /* FATs */
    KfPut16(b + 17, 0); KfPut16(b + 19, 0);
    b[21] = 0xF8;
    KfPut16(b + 22, 0); KfPut16(b + 24, 63); KfPut16(b + 26, 255);
    KfPut32(b + 28, g->Hidden);
    KfPut32(b + 32, g->Tot);
    KfPut32(b + 36, g->FatSz);
    KfPut16(b + 40, 0); KfPut16(b + 42, 0);
    KfPut32(b + 44, KFAT_ROOTCLUS);
    KfPut16(b + 48, 1); KfPut16(b + 50, 6);
    b[64] = 0x80; b[66] = 0x29;
    KfPut32(b + 67, g->VolId);
    for (i = 0; i < 11; i++) b[71 + i] = (unsigned char)lab[i];
    for (i = 0; i < 8; i++) b[82 + i] = (unsigned char)fst[i];
    b[90] = 0xF4; b[91] = 0xEB; b[92] = 0xFD;          /* boot code: hlt; jmp $-1 (never executed on UEFI) */
    b[510] = 0x55; b[511] = 0xAA;
}

static void KfFsInfo(const KFAT_GEOM *g, unsigned char *b)
{
    KfPut32(b + 0, 0x41615252u);
    KfPut32(b + 484, 0x61417272u);
    KfPut32(b + 488, g->Clusters - 1);                 /* cluster 2 (root) is used */
    KfPut32(b + 492, 3);
    KfPut32(b + 508, 0xAA550000u);
}

/* Fill sector lba (0 <= lba < KfMetaSectors) of the new file system into b (g->Bps bytes). */
static void KfSector(const KFAT_GEOM *g, unsigned int lba, unsigned char *b)
{
    unsigned int i;
    for (i = 0; i < g->Bps; i++) b[i] = 0;
    if (lba == 0 || lba == 6) {
        KfBoot(g, b);
    } else if (lba == 1 || lba == 7) {
        KfFsInfo(g, b);
    } else if (lba == g->Rsv || lba == g->Rsv + g->FatSz) {
        KfPut32(b + 0, 0x0FFFFFF8u);
        KfPut32(b + 4, 0x0FFFFFFFu);
        KfPut32(b + 8, 0x0FFFFFFFu);                   /* root directory: one cluster, end of chain */
    } else if (lba == g->Rsv + 2 * g->FatSz) {
        static const char lab[11] = { 'K', 'L', 'I', 'M', 'T', 'E', 'S', 'P', ' ', ' ', ' ' };
        for (i = 0; i < 11; i++) b[i] = (unsigned char)lab[i];
        b[11] = 0x08;                                  /* volume label */
    }
}

#endif
