// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 Ko_KO_CHICKEN
/*
 * klimt_f2fs_resize v0.5 (2026-11-14) - tiny static ARM64 helper for the klimt dual-boot plan B.
 * v0.5: pinscan <new_end_block> reads file paths (one per line) from stdin and checks every file for the pinned
 *       flag in one process; only pinned files get FIEMAP. Replaces the "find -size" filter, which the phone's
 *       toybox (0.8.11-android) did not apply.
 * v0.4: fileinfo <file> = pinned flag (f2fs reports a pinned file as FS_NOCOW_FL) and the physical extents
 *       (FS_IOC_FIEMAP) as 4 KiB block numbers, so a swap/pinned file in the range to be freed can be found.
 * v0.3: NO static/global variables (no .bss). v0.2 crashed with SIGSEGV before running a single instruction on the
 *       phone (kernel 6.6): its .bss-only LOAD segment had p_filesz 0 at a non-page-aligned address, and Linux
 *       < 6.7 binfmt_elf maps it from beyond EOF and then fails padzero() after the point of no return.
 *       All buffers now live on the stack, so the executable has a single R+X LOAD segment.
 * v0.2: numbers are rejected on overflow or above 2^40 blocks (v0.1 wrapped silently).
 * No libc: raw Linux syscalls, so it runs on any Android. Commands:
 *   info   <block device or image>         read the f2fs superblock (block count, segments)
 *   statfs <mountpoint>                    usage of a mounted file system
 *   resize <mountpoint> <new_blocks> --yes online shrink/grow with F2FS_IOC_RESIZE_FS (4 KiB blocks)
 *   fileinfo <file>                        pinned yes/no, extents, first and end physical 4 KiB block
 *   pinscan <new_end_block>                paths on stdin -> "PINNED end first extents path" lines + summary
 * Exit code 0 = success.
 */
typedef unsigned long u64;
typedef unsigned int u32;

#define SYS_ioctl      29
#define SYS_fstatfs    44
#define SYS_openat     56
#define SYS_close      57
#define SYS_write      64
#define SYS_read       63
#define SYS_pread64    67
#define AT_FDCWD       (-100)
#define O_RDONLY       0
#define O_DIRECTORY    0x4000
#define O_NONBLOCK     0x800
#define O_NOFOLLOW     0x8000
#define O_CLOEXEC      0x80000
#define F2FS_SUPER_MAGIC          0xF2F52010u
#define F2FS_IOC_RESIZE_FS        0x4008F510ul   /* _IOW(0xf5, 16, __u64) */
#define FS_IOC_GETFLAGS           0x80086601ul   /* _IOR('f', 1, long) */
#define FS_IOC_FIEMAP             0xC020660Bul   /* _IOWR('f', 11, struct fiemap) */
#define FS_NOCOW_FL               0x00800000u
#define FIEMAP_FLAG_SYNC          0x1u
#define FIEMAP_EXTENT_LAST        0x1u
#define FIEMAP_EXTENT_UNKNOWN     0x2u

__asm__(".text\n.global _start\n_start:\n  mov x0, sp\n  bl cmain\n  mov x8, #94\n  svc #0\n");

static long sc(long n, long a, long b, long c, long d)
{
    register long x8 __asm__("x8") = n;
    register long x0 __asm__("x0") = a;
    register long x1 __asm__("x1") = b;
    register long x2 __asm__("x2") = c;
    register long x3 __asm__("x3") = d;
    __asm__ volatile("svc #0" : "+r"(x0) : "r"(x8), "r"(x1), "r"(x2), "r"(x3) : "memory");
    return x0;
}

static unsigned long slen(const char *s) { unsigned long n = 0; while (s[n]) n++; return n; }
static void out(const char *s) { sc(SYS_write, 1, (long)s, (long)slen(s), 0); }
static void outu(u64 v)
{
    char b[24]; int i = 23;
    b[i] = 0;
    do { b[--i] = (char)('0' + v % 10); v /= 10; } while (v != 0);
    out(&b[i]);
}
static void outi(long v) { if (v < 0) { out("-"); outu((u64)(-v)); } else { outu((u64)v); } }
static int streq(const char *a, const char *b) { while (*a && *a == *b) { a++; b++; } return *a == *b; }
static int parseu(const char *s, u64 *v)
{
    u64 r = 0, d;
    if (*s == 0) return 0;
    for (; *s; s++) {
        if (*s < '0' || *s > '9') return 0;
        d = (u64)(*s - '0');
        if (r > (0xFFFFFFFFFFFFFFFFul - d) / 10) return 0;     /* overflow */
        r = r * 10 + d;
    }
    if (r > (1ul << 40)) return 0;                              /* 4 PiB of 4 KiB blocks: certainly a typo */
    *v = r;
    return 1;
}
static u32 le32(const unsigned char *p) { return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24); }
static u64 le64(const unsigned char *p) { return (u64)le32(p) | ((u64)le32(p + 4) << 32); }

static int cmd_info(const char *dev)
{
    unsigned char buf[8192];
    long fd = sc(SYS_openat, AT_FDCWD, (long)dev, O_RDONLY, 0), n;
    const unsigned char *sb;
    if (fd < 0) { out("open failed errno="); outi(-fd); out("\n"); return 2; }
    n = sc(SYS_pread64, fd, (long)buf, sizeof(buf), 0);
    sc(SYS_close, fd, 0, 0, 0);
    if (n != (long)sizeof(buf)) { out("read failed rc="); outi(n); out("\n"); return 2; }
    sb = buf + 1024;
    if (le32(sb) != F2FS_SUPER_MAGIC) { out("no f2fs superblock at offset 1024\n"); return 3; }
    out("f2fs version "); outu(sb[4] | (sb[5] << 8)); out("."); outu(sb[6] | (sb[7] << 8));
    out("\nlog_blocksize "); outu(le32(sb + 16));
    out("\nlog_blocks_per_seg "); outu(le32(sb + 20));
    out("\nsegs_per_sec "); outu(le32(sb + 24));
    out("\nblock_count "); outu(le64(sb + 36));
    out("\nsection_count "); outu(le32(sb + 44));
    out("\nsegment_count "); outu(le32(sb + 48));
    out("\nsegment_count_main "); outu(le32(sb + 68));
    out("\nsegment0_blkaddr "); outu(le32(sb + 72));
    out("\n");
    return 0;
}

static int cmd_statfs(const char *mp)
{
    long st[32];
    long fd = sc(SYS_openat, AT_FDCWD, (long)mp, O_RDONLY | O_DIRECTORY, 0), r;
    if (fd < 0) { out("open failed errno="); outi(-fd); out("\n"); return 2; }
    r = sc(SYS_fstatfs, fd, (long)st, 0, 0);
    sc(SYS_close, fd, 0, 0, 0);
    if (r < 0) { out("fstatfs failed errno="); outi(-r); out("\n"); return 2; }
    out("f_type 0x"); { char h[17]; int i; u64 v = (u64)st[0]; for (i = 15; i >= 0; i--) { h[i] = "0123456789abcdef"[v & 15]; v >>= 4; } h[16] = 0; out(h); }
    out("\nf_bsize "); outu((u64)st[1]);
    out("\nf_blocks "); outu((u64)st[2]);
    out("\nf_bfree "); outu((u64)st[3]);
    out("\nf_bavail "); outu((u64)st[4]);
    out("\n");
    return 0;
}

static int cmd_resize(const char *mp, const char *nb, const char *yes)
{
    u64 count;
    long fd, r;
    if (!parseu(nb, &count) || count == 0) { out("bad block count\n"); return 1; }
    if (yes == 0 || !streq(yes, "--yes")) { out("refusing: add --yes to really resize\n"); return 1; }
    fd = sc(SYS_openat, AT_FDCWD, (long)mp, O_RDONLY | O_DIRECTORY, 0);
    if (fd < 0) { out("open failed errno="); outi(-fd); out("\n"); return 2; }
    out("F2FS_IOC_RESIZE_FS "); outu(count); out(" blocks ...\n");
    r = sc(SYS_ioctl, fd, (long)F2FS_IOC_RESIZE_FS, (long)&count, 0);
    sc(SYS_close, fd, 0, 0, 0);
    if (r < 0) { out("RESIZE FAILED errno="); outi(-r); out("\n"); return 4; }
    out("RESIZE OK\n");
    return 0;
}

/* physical extent span of an open file; returns 0 or -errno */
static long extent_span(long fd, u64 *nextent, u64 *first, u64 *end)
{
    u64 m[4 + 7 * 64], start = 0;
    long r;
    int loops = 0, last = 0;
    u32 i, mapped;
    *nextent = 0; *first = ~0ul; *end = 0;
    while (!last && loops++ < 100000) {
        m[0] = start; m[1] = ~0ul; m[2] = FIEMAP_FLAG_SYNC; m[3] = 64;
        r = sc(SYS_ioctl, fd, (long)FS_IOC_FIEMAP, (long)m, 0);
        if (r < 0) return r;
        mapped = (u32)(m[2] >> 32);
        if (mapped == 0) break;
        for (i = 0; i < mapped; i++) {
            u64 *e = &m[4 + 7 * i];
            u32 ef = (u32)e[5];
            (*nextent)++;
            if (!(ef & FIEMAP_EXTENT_UNKNOWN)) {
                if (e[1] / 4096 < *first) *first = e[1] / 4096;
                if ((e[1] + e[2] + 4095) / 4096 > *end) *end = (e[1] + e[2] + 4095) / 4096;
            }
            start = e[0] + e[2];
            if (ef & FIEMAP_EXTENT_LAST) last = 1;
        }
    }
    return 0;
}

static void check_one(const char *path, u64 limit, u64 *cnt)
{
    u64 fl = 0, n, first, end;
    long fd = sc(SYS_openat, AT_FDCWD, (long)path, O_RDONLY | O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC, 0), r;
    cnt[0]++;
    if (fd < 0) { cnt[1]++; return; }
    r = sc(SYS_ioctl, fd, (long)FS_IOC_GETFLAGS, (long)&fl, 0);
    if (r < 0) { cnt[2]++; sc(SYS_close, fd, 0, 0, 0); return; }
    if ((u32)fl & FS_NOCOW_FL) {
        cnt[3]++;
        r = extent_span(fd, &n, &first, &end);
        if (r < 0) { out("PINNED ? ? ? "); out(path); out(" fiemap_errno="); outi(-r); out("\n"); cnt[4]++; }
        else {
            out("PINNED "); outu(end); out(" "); if (first == ~0ul) out("none"); else outu(first);
            out(" "); outu(n); out(" "); out(path); out("\n");
            if (end > limit) cnt[4]++;
        }
    }
    sc(SYS_close, fd, 0, 0, 0);
}

static int cmd_pinscan(const char *nb)
{
    char buf[16384], line[4100];
    u64 limit, cnt[5] = {0, 0, 0, 0, 0};
    long n, i, len = 0;
    int skip = 0;
    if (!parseu(nb, &limit)) { out("bad block number\n"); return 1; }
    for (;;) {
        n = sc(SYS_read, 0, (long)buf, sizeof(buf), 0);
        if (n < 0) { out("read failed errno="); outi(-n); out("\n"); return 2; }
        if (n == 0) break;
        for (i = 0; i < n; i++) {
            char c = buf[i];
            if (c == '\n') {
                if (!skip && len > 0) { line[len] = 0; check_one(line, limit, cnt); }
                len = 0; skip = 0;
            } else if (len < (long)sizeof(line) - 1) line[len++] = c;
            else skip = 1;                           /* path too long: ignored, counted below */
        }
    }
    if (!skip && len > 0) { line[len] = 0; check_one(line, limit, cnt); }
    out("SUMMARY files "); outu(cnt[0]); out(" open_failed "); outu(cnt[1]); out(" getflags_failed "); outu(cnt[2]);
    out(" pinned "); outu(cnt[3]); out(" pinned_beyond_or_unknown "); outu(cnt[4]); out("\n");
    return 0;
}

static int cmd_fileinfo(const char *path)
{
    u64 fl = 0, nextent = 0, bytes = 0, first = ~0ul, end = 0, start = 0, unknown = 0;
    u64 m[4 + 7 * 64];                              /* struct fiemap + 64 x struct fiemap_extent (56 B) */
    long fd = sc(SYS_openat, AT_FDCWD, (long)path, O_RDONLY, 0), r;
    int loops = 0, last = 0;
    u32 i, mapped;
    if (fd < 0) { out("open failed errno="); outi(-fd); out("\n"); return 2; }
    r = sc(SYS_ioctl, fd, (long)FS_IOC_GETFLAGS, (long)&fl, 0);
    out("pinned "); out(r < 0 ? "unknown" : (((u32)fl & FS_NOCOW_FL) ? "yes" : "no")); out("\n");
    while (!last && loops++ < 100000) {
        m[0] = start;                               /* fm_start */
        m[1] = ~0ul;                                /* fm_length */
        m[2] = FIEMAP_FLAG_SYNC;                    /* fm_flags, fm_mapped_extents = 0 */
        m[3] = 64;                                  /* fm_extent_count = 64, fm_reserved = 0 */
        r = sc(SYS_ioctl, fd, (long)FS_IOC_FIEMAP, (long)m, 0);
        if (r < 0) { out("fiemap failed errno="); outi(-r); out("\n"); sc(SYS_close, fd, 0, 0, 0); return 2; }
        mapped = (u32)(m[2] >> 32);
        if (mapped == 0) break;
        for (i = 0; i < mapped; i++) {
            u64 *e = &m[4 + 7 * i];                 /* logical, physical, length, reserved x2, flags|reserved */
            u32 ef = (u32)e[5];
            nextent++;
            bytes += e[2];
            if (ef & FIEMAP_EXTENT_UNKNOWN) unknown++;
            else {
                if (e[1] / 4096 < first) first = e[1] / 4096;
                if ((e[1] + e[2] + 4095) / 4096 > end) end = (e[1] + e[2] + 4095) / 4096;
            }
            start = e[0] + e[2];
            if (ef & FIEMAP_EXTENT_LAST) last = 1;
        }
    }
    sc(SYS_close, fd, 0, 0, 0);
    out("extents "); outu(nextent);
    out("\nbytes "); outu(bytes);
    out("\nunknown_extents "); outu(unknown);
    out("\nfirst_block "); if (nextent && first != ~0ul) outu(first); else out("none");
    out("\nend_block "); outu(end);
    out("\n");
    return 0;
}

long cmain(long *sp)
{
    long argc = sp[0];
    char **argv = (char **)(sp + 1);
    if (argc >= 3 && streq(argv[1], "info")) return cmd_info(argv[2]);
    if (argc >= 3 && streq(argv[1], "statfs")) return cmd_statfs(argv[2]);
    if (argc >= 4 && streq(argv[1], "resize")) return cmd_resize(argv[2], argv[3], argc >= 5 ? argv[4] : 0);
    if (argc >= 3 && streq(argv[1], "fileinfo")) return cmd_fileinfo(argv[2]);
    if (argc >= 3 && streq(argv[1], "pinscan")) return cmd_pinscan(argv[2]);
    out("klimt_f2fs_resize v0.5\n  info <dev|image>\n  statfs <mountpoint>\n  resize <mountpoint> <new_4k_blocks> --yes\n  fileinfo <file>\n  pinscan <new_end_block>  (paths on stdin)\n");
    return 1;
}
