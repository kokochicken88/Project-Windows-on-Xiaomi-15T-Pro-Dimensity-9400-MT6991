// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 Ko_KO_CHICKEN
/*
 * klimt_gpt v0.2 (2026-11-14)
 * v0.2: plan change "diskguid:random" gives an all-zero disk GUID a random v4 GUID (both headers). Windows needs a
 *       real disk GUID: with GUID 0 diskpart could online the disk but not clear its read-only attribute.
 * v0.1 (2026-11-14) - tiny static ARM64 GPT tool for the klimt dual-boot plan B.
 * Why not sgdisk: the phone's /system/bin/sgdisk is a stripped vold build (no -v/-p/-i/-P), and full sgdisk
 * rewrites more of the GPT than needed (growing the table from 97 entries it rounds up to 128, moves the first
 * usable LBA 8 -> 6, the last usable LBA and the backup array). This tool changes ONLY:
 *   - NumberOfPartitionEntries (97 -> 100: still the same 4 LBAs, below the preloader limit of 128 / 16 KiB),
 *   - the last LBA of one existing entry (userdata shrink),
 *   - new entries in slots that are all zero today,
 *   - the two CRC fields of each header.
 * Every other byte (protective MBR, disk GUID, usable range, table and backup locations, all other entries,
 * reserved header bytes) is copied unchanged. No libc, no static variables (single R+X LOAD segment).
 * Commands:
 *   show <dev|image>                         verify primary+backup GPT and print headers and used entries
 *   showfiles <primary.bin> <backup.bin> <total_lbas>   same, from region files written by "plan"
 *   plan <dev|image> <outdir> <new_entry_count> <change>...   build the new GPT in memory and write
 *        <outdir>/old_primary.bin old_backup.bin new_primary.bin new_backup.bin + region.txt (never the disk)
 *        change = shrink:<n>:<new_last_lba>   or   add:<n>:<first>:<last>:<EF00|0C01|0700>:<name>   or   diskguid:random
 *   write <dev> <outdir> --yes               write new_*.bin, only if the disk still equals old_*.bin
 * A disk must have 4096-byte logical sectors; an image file is read as 4096-byte sectors.
 * Exit code 0 = success.
 */
typedef unsigned long u64;
typedef unsigned int u32;
typedef unsigned short u16;
typedef unsigned char u8;

#define SYS_ioctl      29
#define SYS_openat     56
#define SYS_close      57
#define SYS_read       63
#define SYS_write      64
#define SYS_pread64    67
#define SYS_pwrite64   68
#define SYS_fstat      80
#define SYS_fsync      82
#define SYS_getrandom  278
#define AT_FDCWD       (-100)
#define O_RDONLY       0
#define O_WRONLY       1
#define O_RDWR         2
#define O_CREAT        0x40
#define O_EXCL         0x80
#define O_TRUNC        0x200
#define O_CLOEXEC      0x80000
#define BLKSSZGET      0x1268ul
#define BLKGETSIZE64   0x80081272ul
#define BLKFLSBUF      0x1261ul
#define SEC            4096
#define MAXREG         16                 /* region of at most 16 sectors (64 KiB) */
#define MAXENT         128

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

/* the compiler may emit calls to these even with -ffreestanding */
void *memset(void *d, int c, unsigned long n) { u8 *p = d; while (n--) *p++ = (u8)c; return d; }
void *memcpy(void *d, const void *s, unsigned long n) { u8 *p = d; const u8 *q = s; while (n--) *p++ = *q++; return d; }
static int mcmp(const void *a, const void *b, unsigned long n)
{
    const u8 *p = a, *q = b;
    for (; n; n--, p++, q++) if (*p != *q) return 1;
    return 0;
}
static int allzero(const u8 *p, unsigned long n) { for (; n; n--) if (*p++) return 0; return 1; }

static unsigned long slen(const char *s) { unsigned long n = 0; while (s[n]) n++; return n; }
static void out(const char *s) { sc(SYS_write, 1, (long)s, (long)slen(s), 0); }
static void outu(u64 v)
{
    char b[24]; int i = 23;
    b[i] = 0;
    do { b[--i] = (char)('0' + v % 10); v /= 10; } while (v != 0);
    out(&b[i]);
}
static void outi(long v) { if (v < 0) { out("-"); outu((u64)(-v)); } else outu((u64)v); }
static void outhex(u64 v, int digits)
{
    char h[17]; int i;
    for (i = digits - 1; i >= 0; i--) { h[i] = "0123456789ABCDEF"[v & 15]; v >>= 4; }
    h[digits] = 0;
    out(h);
}
static int streq(const char *a, const char *b) { while (*a && *a == *b) { a++; b++; } return *a == *b; }
static int fail(const char *m) { out("ERROR "); out(m); out("\n"); return 1; }
static int failn(const char *m, long v) { out("ERROR "); out(m); out(" "); outi(v); out("\n"); return 1; }

static u32 le32(const u8 *p) { return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24); }
static u64 le64(const u8 *p) { return (u64)le32(p) | ((u64)le32(p + 4) << 32); }
static void put32(u8 *p, u32 v) { p[0] = (u8)v; p[1] = (u8)(v >> 8); p[2] = (u8)(v >> 16); p[3] = (u8)(v >> 24); }
static void put64(u8 *p, u64 v) { put32(p, (u32)v); put32(p + 4, (u32)(v >> 32)); }

static u32 crc32(const u8 *p, unsigned long n)
{
    u32 c = 0xFFFFFFFFu; int k;
    while (n--) { c ^= *p++; for (k = 0; k < 8; k++) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u))); }
    return ~c;
}

/* parse a decimal number up to 2^40; field ends at ':' or NUL; advances *s */
static int pnum(const char **s, u64 *v)
{
    u64 r = 0; const char *p = *s;
    if (*p < '0' || *p > '9') return 0;
    for (; *p >= '0' && *p <= '9'; p++) { r = r * 10 + (u64)(*p - '0'); if (r > (1ul << 40)) return 0; }
    if (*p != ':' && *p != 0) return 0;
    *v = r; *s = p;
    return 1;
}

static void outguid(const u8 *g)
{
    outhex(le32(g), 8); out("-"); outhex(g[4] | (g[5] << 8), 4); out("-"); outhex(g[6] | (g[7] << 8), 4); out("-");
    outhex(((u64)g[8] << 8) | g[9], 4); out("-");
    outhex(((u64)g[10] << 40) | ((u64)g[11] << 32) | ((u64)g[12] << 24) | ((u64)g[13] << 16) | ((u64)g[14] << 8) | g[15], 12);
}
static int hexv(char c) { if (c >= '0' && c <= '9') return c - '0'; if (c >= 'A' && c <= 'F') return c - 'A' + 10; if (c >= 'a' && c <= 'f') return c - 'a' + 10; return -1; }
/* text GUID -> on-disk mixed-endian bytes */
static int pguid(const char *t, u8 *g)
{
    u8 b[16]; int i = 0, n = 0;
    for (; *t && n < 32; t++) {
        int v;
        if (*t == '-') continue;
        v = hexv(*t);
        if (v < 0) return 0;
        if (n & 1) b[i++] |= (u8)v; else b[i] = (u8)(v << 4);
        n++;
    }
    if (n != 32 || *t) return 0;
    g[0] = b[3]; g[1] = b[2]; g[2] = b[1]; g[3] = b[0]; g[4] = b[5]; g[5] = b[4]; g[6] = b[7]; g[7] = b[6];
    for (i = 8; i < 16; i++) g[i] = b[i];
    return 1;
}

/* ---------------- disk access ---------------- */
struct disk { long fd; u64 total; };

static int dopen(const char *path, int rw, struct disk *d)
{
    u64 sz = 0; int ss = 0; long st[16], r;
    d->fd = sc(SYS_openat, AT_FDCWD, (long)path, (rw ? O_RDWR : O_RDONLY) | O_CLOEXEC, 0);
    if (d->fd < 0) return failn("open failed errno", -d->fd);
    r = sc(SYS_fstat, d->fd, (long)st, 0, 0);
    if (r < 0) return failn("fstat failed errno", -r);
    if ((((u32)st[2]) & 0170000u) == 0060000u) {                /* block device */
        r = sc(SYS_ioctl, d->fd, (long)BLKSSZGET, (long)&ss, 0);
        if (r < 0 || ss != SEC) return failn("logical sector size is not 4096:", ss);
        r = sc(SYS_ioctl, d->fd, (long)BLKGETSIZE64, (long)&sz, 0);
        if (r < 0) return failn("BLKGETSIZE64 failed errno", -r);
    } else if ((((u32)st[2]) & 0170000u) == 0100000u) {         /* regular file (test image) */
        sz = (u64)st[6];
    } else return fail("not a block device or regular file");
    if (sz % SEC || sz / SEC < 64) return fail("bad disk size");
    d->total = sz / SEC;
    return 0;
}
static int rd(struct disk *d, u64 lba, u8 *buf, u64 n)
{
    long r = sc(SYS_pread64, d->fd, (long)buf, (long)(n * SEC), (long)(lba * SEC));
    if (r != (long)(n * SEC)) return failn("read failed at lba", (long)lba);
    return 0;
}

/* ---------------- GPT model ---------------- */
struct gpt {
    u64 total;                     /* sectors on disk */
    u8 pri[MAXREG * SEC];          /* LBA 0 .. npri-1 (protective MBR, header, array, gap up to first usable) */
    u64 npri;
    u8 bak[MAXREG * SEC];          /* LBA bstart .. total-1 (backup array, gap, backup header) */
    u64 bstart, nbak;
};
/* header fields */
#define H_SIG 0
#define H_REV 8
#define H_SIZE 12
#define H_CRC 16
#define H_CUR 24
#define H_ALT 32
#define H_FIRST 40
#define H_LAST 48
#define H_GUID 56
#define H_ENT 72
#define H_NUM 80
#define H_ESZ 84
#define H_ACRC 88

static u8 *phdr(struct gpt *g) { return g->pri + SEC; }
static u8 *bhdr(struct gpt *g) { return g->bak + (g->nbak - 1) * SEC; }
static u8 *parr(struct gpt *g) { return g->pri + le64(phdr(g) + H_ENT) * SEC; }
static u8 *barr(struct gpt *g) { return g->bak + (le64(bhdr(g) + H_ENT) - g->bstart) * SEC; }

static u32 hcrc(const u8 *h)
{
    u8 t[512]; u32 n = le32(h + H_SIZE);
    memcpy(t, h, n);
    put32(t + H_CRC, 0);
    return crc32(t, n);
}

/* check one header; which: 0 primary, 1 backup */
static int chkhdr(struct gpt *g, const u8 *h, const u8 *arr, int which)
{
    u64 n = le32(h + H_NUM), esz = le32(h + H_ESZ);
    if (mcmp(h, "EFI PART", 8)) return fail(which ? "backup header signature" : "primary header signature");
    if (le32(h + H_REV) != 0x10000u) return fail("header revision is not 1.0");
    if (le32(h + H_SIZE) < 92 || le32(h + H_SIZE) > 512) return fail("header size");
    if (hcrc(h) != le32(h + H_CRC)) return fail(which ? "backup header CRC" : "primary header CRC");
    if (le64(h + H_CUR) != (which ? g->total - 1 : 1)) return fail("header current LBA");
    if (le64(h + H_ALT) != (which ? 1 : g->total - 1)) return fail("header alternate LBA");
    if (esz != 128) return fail("partition entry size is not 128");
    if (n == 0 || n > MAXENT) return failn("partition entry count", (long)n);
    if (crc32(arr, n * esz) != le32(h + H_ACRC)) return fail(which ? "backup entry array CRC" : "primary entry array CRC");
    return 0;
}

/* load: primary region LBA 0..first_usable-1, backup region backup_array_lba..total-1 */
static int load_disk(struct disk *d, struct gpt *g)
{
    u8 h[SEC];
    u64 first, alt, n, bent, bsec;
    g->total = d->total;
    if (rd(d, 1, h, 1)) return 1;
    first = le64(h + H_FIRST); alt = le64(h + H_ALT); n = le32(h + H_NUM);
    if (mcmp(h, "EFI PART", 8)) return fail("primary header signature");
    if (le64(h + H_ENT) != 2 || first < 3 || first > MAXREG) return fail("unexpected primary table location / first usable LBA");
    if (alt != g->total - 1) return fail("backup header is not at the last LBA");
    g->npri = first;
    if (rd(d, 0, g->pri, g->npri)) return 1;
    if (rd(d, alt, h, 1)) return 1;
    bent = le64(h + H_ENT);
    bsec = (n * 128 + SEC - 1) / SEC;
    if (bent <= le64(phdr(g) + H_LAST) || bent >= alt || alt - bent + 1 > MAXREG || bent + bsec > alt)
        return fail("unexpected backup table location");
    g->bstart = bent; g->nbak = alt - bent + 1;
    if (rd(d, g->bstart, g->bak, g->nbak)) return 1;
    return 0;
}
static int load_files(const char *pf, const char *bf, u64 total, struct gpt *g)
{
    long fd, r; u64 m;
    const char *nm[2] = { pf, bf };
    u8 *buf[2] = { g->pri, g->bak };
    int i;
    g->total = total;
    for (i = 0; i < 2; i++) {
        fd = sc(SYS_openat, AT_FDCWD, (long)nm[i], O_RDONLY | O_CLOEXEC, 0);
        if (fd < 0) return failn("open region file failed errno", -fd);
        r = sc(SYS_read, fd, (long)buf[i], MAXREG * SEC, 0);
        m = 0;
        if (r > 0) { long r2 = sc(SYS_read, fd, (long)(buf[i] + r), MAXREG * SEC - r, 0); if (r2 != 0) r = -1; }
        sc(SYS_close, fd, 0, 0, 0);
        if (r <= 0 || r % SEC) return fail("bad region file size");
        m = (u64)r / SEC;
        if (i == 0) g->npri = m; else g->nbak = m;
    }
    g->bstart = total - g->nbak;
    if (g->npri < 3) return fail("primary region too small");
    if (le64(phdr(g) + H_ENT) != 2 || le64(phdr(g) + H_FIRST) != g->npri) return fail("primary region does not end at the first usable LBA");
    if (le64(bhdr(g) + H_ENT) != g->bstart) return fail("backup region does not start at the backup array");
    return 0;
}

/* full verification of a loaded GPT; returns 0 if consistent */
static int verify(struct gpt *g)
{
    u8 *p = phdr(g), *b = bhdr(g);
    u64 n = le32(p + H_NUM), i, j, first = le64(p + H_FIRST), last = le64(p + H_LAST);
    u64 asec = (n * 128 + SEC - 1) / SEC;
    if (chkhdr(g, p, parr(g), 0) || chkhdr(g, b, barr(g), 1)) return 1;
    if (2 + asec > first) return fail("primary entry array overlaps the usable area");
    if (le64(b + H_ENT) <= last || le64(b + H_ENT) + asec > g->total - 1) return fail("backup entry array location");
    if (first > last || last >= le64(b + H_ENT)) return fail("usable range");
    if (le64(b + H_FIRST) != first || le64(b + H_LAST) != last || mcmp(p + H_GUID, b + H_GUID, 16) ||
        le32(b + H_NUM) != n || le32(b + H_ESZ) != 128 || le32(b + H_ACRC) != le32(p + H_ACRC) || le32(b + H_SIZE) != le32(p + H_SIZE))
        return fail("backup header does not mirror the primary header");
    if (mcmp(parr(g), barr(g), n * 128)) return fail("backup entry array differs from the primary");
    if (g->pri[510] != 0x55 || g->pri[511] != 0xAA || g->pri[446 + 4] != 0xEE) return fail("protective MBR");
    for (i = 0; i < n; i++) {
        const u8 *e = parr(g) + i * 128;
        u64 s = le64(e + 32), t = le64(e + 40);
        if (allzero(e, 16)) { if (!allzero(e, 128)) return failn("unused entry is not all zero:", (long)(i + 1)); continue; }
        if (s > t || s < first || t > last) return failn("entry outside the usable range:", (long)(i + 1));
        for (j = 0; j < i; j++) {
            const u8 *f = parr(g) + j * 128;
            if (allzero(f, 16)) continue;
            if (!(t < le64(f + 32) || s > le64(f + 40))) return failn("entries overlap:", (long)(i + 1));
        }
    }
    return 0;
}

static void print(struct gpt *g)
{
    int w; u64 i, k;
    for (w = 0; w < 2; w++) {
        u8 *h = w ? bhdr(g) : phdr(g);
        out(w ? "H backup " : "H primary ");
        out("cur "); outu(le64(h + H_CUR)); out(" alt "); outu(le64(h + H_ALT));
        out(" first "); outu(le64(h + H_FIRST)); out(" last "); outu(le64(h + H_LAST));
        out(" entries_lba "); outu(le64(h + H_ENT)); out(" count "); outu(le32(h + H_NUM)); out(" esz "); outu(le32(h + H_ESZ));
        out(" hdrsize "); outu(le32(h + H_SIZE)); out(" disk_guid "); outguid(h + H_GUID);
        out(" hcrc "); outhex(le32(h + H_CRC), 8); out(" acrc "); outhex(le32(h + H_ACRC), 8); out("\n");
    }
    out("D total "); outu(g->total); out(" primary_region 0-"); outu(g->npri - 1);
    out(" backup_region "); outu(g->bstart); out("-"); outu(g->total - 1); out("\n");
    for (i = 0; i < le32(phdr(g) + H_NUM); i++) {
        const u8 *e = parr(g) + i * 128;
        char nm[37];
        if (allzero(e, 16)) continue;
        for (k = 0; k < 36; k++) { u16 c = (u16)(e[56 + 2 * k] | (e[57 + 2 * k] << 8)); nm[k] = (char)(c == 0 ? 0 : (c >= 0x21 && c < 0x7F) ? c : '?'); if (!c) break; }
        nm[k < 36 ? k : 36] = 0;
        out("P "); outu(i + 1); out(" "); outu(le64(e + 32)); out(" "); outu(le64(e + 40)); out(" ");
        outguid(e); out(" "); outguid(e + 16); out(" "); outhex(le64(e + 48), 16); out(" "); out(nm); out("\n");
    }
}

/* rewrite both headers after the arrays changed */
static void reseal(struct gpt *g, u32 n)
{
    int w;
    for (w = 0; w < 2; w++) {
        u8 *h = w ? bhdr(g) : phdr(g);
        u8 *a = w ? barr(g) : parr(g);
        put32(h + H_NUM, n);
        put32(h + H_ACRC, crc32(a, (u64)n * 128));
        put32(h + H_CRC, hcrc(h));
    }
}

static int wfile(const char *dir, const char *name, const u8 *buf, u64 n)
{
    char p[512]; unsigned long a = slen(dir), b = slen(name);
    long fd, r;
    if (a + b + 2 > sizeof(p)) return fail("path too long");
    memcpy(p, dir, a); p[a] = '/'; memcpy(p + a + 1, name, b + 1);
    fd = sc(SYS_openat, AT_FDCWD, (long)p, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (fd < 0) return failn("create output file failed errno", -fd);
    r = sc(SYS_write, fd, (long)buf, (long)n, 0);
    sc(SYS_fsync, fd, 0, 0, 0);
    sc(SYS_close, fd, 0, 0, 0);
    if (r != (long)n) return fail("write output file failed");
    return 0;
}

static int cmd_show(const char *dev)
{
    struct disk d; struct gpt g; int r;
    if (dopen(dev, 0, &d) || load_disk(&d, &g)) return 1;
    sc(SYS_close, d.fd, 0, 0, 0);
    r = verify(&g);
    print(&g);
    out(r ? "VERIFY FAIL\n" : "VERIFY OK\n");
    return r;
}
static int cmd_showfiles(const char *pf, const char *bf, const char *tot)
{
    struct gpt g; u64 t; const char *s = tot; int r;
    if (!pnum(&s, &t) || *s) return fail("bad total");
    if (load_files(pf, bf, t, &g)) return 1;
    r = verify(&g);
    print(&g);
    out(r ? "VERIFY FAIL\n" : "VERIFY OK\n");
    return r;
}

static int cmd_plan(int argc, char **argv)
{
    struct disk d; struct gpt o, g;
    u64 newn, oldn, asec, i, j;
    const char *s;
    u8 changed[MAXENT];
    int a, newguid = 0;
    if (dopen(argv[2], 0, &d) || load_disk(&d, &o)) return 1;
    sc(SYS_close, d.fd, 0, 0, 0);
    if (verify(&o)) return fail("current GPT does not verify; nothing planned");
    s = argv[4];
    if (!pnum(&s, &newn) || *s) return fail("bad new entry count");
    oldn = le32(phdr(&o) + H_NUM);
    asec = (oldn * 128 + SEC - 1) / SEC;
    if (newn < oldn || newn > MAXENT) return failn("new entry count must be >= current and <= 128:", (long)newn);
    if ((newn * 128 + SEC - 1) / SEC != asec) return fail("new entry count would change the number of table sectors");
    /* the bytes the larger table will cover must be zero today in both copies */
    if (!allzero(parr(&o) + oldn * 128, (newn - oldn) * 128) || !allzero(barr(&o) + oldn * 128, (newn - oldn) * 128))
        return fail("table slack beyond the current entries is not zero");
    g = o;
    for (i = 0; i < MAXENT; i++) changed[i] = 0;
    for (a = 5; a < argc; a++) {
        u64 idx, f, l, k;
        u8 *pe, *be;
        s = argv[a];
        if (s[0] == 's' && s[1] == 'h' && s[2] == 'r' && s[3] == 'i' && s[4] == 'n' && s[5] == 'k' && s[6] == ':') {
            s += 7;
            if (!pnum(&s, &idx) || *s++ != ':' || !pnum(&s, &l) || *s) return fail("bad shrink:<n>:<last>");
            if (idx < 1 || idx > oldn || changed[idx - 1]) return failn("shrink: bad or repeated entry", (long)idx);
            pe = parr(&g) + (idx - 1) * 128; be = barr(&g) + (idx - 1) * 128;
            if (allzero(pe, 16)) return failn("shrink: entry is unused", (long)idx);
            if (l < le64(pe + 32) || l >= le64(pe + 40)) return fail("shrink: new last LBA must be >= first and < current last");
            put64(pe + 40, l); put64(be + 40, l);
            changed[idx - 1] = 1;
        } else if (s[0] == 'a' && s[1] == 'd' && s[2] == 'd' && s[3] == ':') {
            const char *type; u8 tg[16], ug[16];
            s += 4;
            if (!pnum(&s, &idx) || *s++ != ':' || !pnum(&s, &f) || *s++ != ':' || !pnum(&s, &l) || *s++ != ':') return fail("bad add:<n>:<first>:<last>:<type>:<name>");
            if (s[0] && s[1] && s[2] && s[3] && s[4] == ':') {
                if (s[0] == 'E' && s[1] == 'F' && s[2] == '0' && s[3] == '0') type = "C12A7328-F81F-11D2-BA4B-00A0C93EC93B";
                else if (s[0] == '0' && s[1] == 'C' && s[2] == '0' && s[3] == '1') type = "E3C9E316-0B5C-4DB8-817D-F92DF00215AE";
                else if (s[0] == '0' && s[1] == '7' && s[2] == '0' && s[3] == '0') type = "EBD0A0A2-B9E5-4433-87C0-68B6B72699C7";
                else return fail("add: type must be EF00, 0C01 or 0700");
            } else return fail("add: type must be EF00, 0C01 or 0700");
            s += 5;
            if (slen(s) < 1 || slen(s) > 36) return fail("add: name must be 1..36 characters");
            for (k = 0; s[k]; k++) if (s[k] < 0x21 || s[k] > 0x7E) return fail("add: name must be printable ASCII without spaces");
            if (idx <= oldn || idx > newn || changed[idx - 1]) return failn("add: entry must be a new slot above the current count:", (long)idx);
            if (f > l || f < le64(phdr(&g) + H_FIRST) || l > le64(phdr(&g) + H_LAST)) return fail("add: range outside the usable area");
            pe = parr(&g) + (idx - 1) * 128; be = barr(&g) + (idx - 1) * 128;
            if (!allzero(pe, 128) || !allzero(be, 128)) return failn("add: slot is not empty", (long)idx);
            if (!pguid(type, tg)) return fail("internal type GUID");
            if (sc(SYS_getrandom, (long)ug, 16, 0, 0) != 16) return fail("getrandom failed");
            ug[7] = (u8)((ug[7] & 0x0F) | 0x40);             /* version 4 (byte 7 = high byte of time_hi, LE) */
            ug[8] = (u8)((ug[8] & 0x3F) | 0x80);             /* RFC 4122 variant */
            memcpy(pe, tg, 16); memcpy(pe + 16, ug, 16); put64(pe + 32, f); put64(pe + 40, l); put64(pe + 48, 0);
            for (k = 0; s[k]; k++) { pe[56 + 2 * k] = (u8)s[k]; pe[57 + 2 * k] = 0; }
            memcpy(be, pe, 128);
            changed[idx - 1] = 1;
        } else if (streq(s, "diskguid:random")) {
            u8 dg[16];
            if (newguid) return fail("diskguid given twice");
            if (!allzero(phdr(&g) + H_GUID, 16) || !allzero(bhdr(&g) + H_GUID, 16)) return fail("diskguid: the disk GUID is not all zero - refusing to replace a real one");
            if (sc(SYS_getrandom, (long)dg, 16, 0, 0) != 16) return fail("getrandom failed");
            dg[7] = (u8)((dg[7] & 0x0F) | 0x40);
            dg[8] = (u8)((dg[8] & 0x3F) | 0x80);
            memcpy(phdr(&g) + H_GUID, dg, 16);
            memcpy(bhdr(&g) + H_GUID, dg, 16);
            newguid = 1;
        } else return fail("change must be shrink:..., add:... or diskguid:random");
    }
    reseal(&g, (u32)newn);
    if (verify(&g)) return fail("planned GPT does not verify; nothing written");
    /* prove that only the intended bytes changed */
    if (mcmp(o.pri, g.pri, SEC)) return fail("internal: protective MBR changed");
    for (i = 0; i < oldn; i++)
        if (!changed[i] && mcmp(parr(&o) + i * 128, parr(&g) + i * 128, 128)) return failn("internal: untouched entry changed", (long)(i + 1));
    {   /* headers: only NUM, ACRC, CRC may differ */
        int w;
        for (w = 0; w < 2; w++) {
            u8 *x = w ? bhdr(&o) : phdr(&o), *y = w ? bhdr(&g) : phdr(&g);
            for (j = 0; j < SEC; j++) {
                if ((j >= H_CRC && j < H_CRC + 4) || (j >= H_NUM && j < H_NUM + 4) || (j >= H_ACRC && j < H_ACRC + 4)) continue;
                if (newguid && j >= H_GUID && j < H_GUID + 16) continue;
                if (x[j] != y[j]) return failn("internal: header byte changed at offset", (long)j);
            }
        }
        for (j = (2 + asec) * SEC; j < o.npri * SEC; j++) if (o.pri[j] != g.pri[j]) return fail("internal: primary gap changed");
    }
    if (wfile(argv[3], "old_primary.bin", o.pri, o.npri * SEC) || wfile(argv[3], "old_backup.bin", o.bak, o.nbak * SEC) ||
        wfile(argv[3], "new_primary.bin", g.pri, g.npri * SEC) || wfile(argv[3], "new_backup.bin", g.bak, g.nbak * SEC)) return 1;
    {
        char t[160]; char *p = t; u64 v[4] = { 0, g.npri, g.bstart, g.nbak }; int k;
        for (k = 0; k < 4; k++) {
            char b[24]; int q = 23; u64 x = v[k];
            b[q] = 0; do { b[--q] = (char)('0' + x % 10); x /= 10; } while (x);
            { unsigned long L = slen(&b[q]); memcpy(p, &b[q], L); p += L; }
            *p++ = k == 3 ? '\n' : ' ';
        }
        if (wfile(argv[3], "region.txt", (u8 *)t, (u64)(p - t))) return 1;
    }
    print(&g);
    out("PLAN OK\n");
    return 0;
}

static int rdfile(const char *dir, const char *name, u8 *buf, u64 *n)
{
    char p[512]; unsigned long a = slen(dir), b = slen(name);
    long fd, r, r2;
    if (a + b + 2 > sizeof(p)) return fail("path too long");
    memcpy(p, dir, a); p[a] = '/'; memcpy(p + a + 1, name, b + 1);
    fd = sc(SYS_openat, AT_FDCWD, (long)p, O_RDONLY | O_CLOEXEC, 0);
    if (fd < 0) return failn("open plan file failed errno", -fd);
    r = sc(SYS_read, fd, (long)buf, MAXREG * SEC, 0);
    r2 = r > 0 ? sc(SYS_read, fd, (long)(buf + r), MAXREG * SEC - r, 0) : 0;
    sc(SYS_close, fd, 0, 0, 0);
    if (r <= 0 || r % SEC || r2 != 0) return fail("bad plan file size");
    *n = (u64)r / SEC;
    return 0;
}

static int cmd_write(const char *dev, const char *dir, const char *yes)
{
    struct disk d; struct gpt cur, nw;
    u8 op[MAXREG * SEC], ob[MAXREG * SEC];
    u64 nop, nob, nnp, nnb;
    long r;
    if (yes == 0 || !streq(yes, "--yes")) return fail("refusing: add --yes to really write the GPT");
    if (rdfile(dir, "old_primary.bin", op, &nop) || rdfile(dir, "old_backup.bin", ob, &nob) ||
        rdfile(dir, "new_primary.bin", nw.pri, &nnp) || rdfile(dir, "new_backup.bin", nw.bak, &nnb)) return 1;
    if (nop != nnp || nob != nnb) return fail("plan files do not match in size");
    if (dopen(dev, 1, &d) || load_disk(&d, &cur)) return 1;
    if (cur.npri != nop || cur.nbak != nob || mcmp(cur.pri, op, nop * SEC) || mcmp(cur.bak, ob, nob * SEC))
        return fail("the disk GPT is not the one the plan was made from; nothing written");
    nw.total = cur.total; nw.npri = nnp; nw.nbak = nnb; nw.bstart = cur.total - nnb;
    if (le64(bhdr(&nw) + H_ENT) != nw.bstart || verify(&nw)) return fail("new plan files do not verify; nothing written");
    /* backup first, then primary: an interruption leaves at least one complete, valid copy */
    r = sc(SYS_pwrite64, d.fd, (long)nw.bak, (long)(nnb * SEC), (long)(nw.bstart * SEC));
    if (r != (long)(nnb * SEC)) return failn("BACKUP WRITE FAILED rc", r);
    r = sc(SYS_fsync, d.fd, 0, 0, 0);
    if (r < 0) return failn("fsync after backup failed errno", -r);
    r = sc(SYS_pwrite64, d.fd, (long)(nw.pri + SEC), (long)((nnp - 1) * SEC), SEC);  /* LBA 1.. (MBR untouched) */
    if (r != (long)((nnp - 1) * SEC)) return failn("PRIMARY WRITE FAILED rc", r);
    r = sc(SYS_fsync, d.fd, 0, 0, 0);
    if (r < 0) return failn("fsync after primary failed errno", -r);
    sc(SYS_ioctl, d.fd, (long)BLKFLSBUF, 0, 0);
    if (load_disk(&d, &cur)) return 1;
    sc(SYS_close, d.fd, 0, 0, 0);
    if (mcmp(cur.pri, nw.pri, nnp * SEC) || mcmp(cur.bak, nw.bak, nnb * SEC)) return fail("READ-BACK DIFFERS FROM THE PLAN");
    if (verify(&cur)) return fail("READ-BACK DOES NOT VERIFY");
    out("WRITE OK\n");
    return 0;
}

long cmain(long *sp)
{
    long argc = sp[0];
    char **argv = (char **)(sp + 1);
    if (argc == 3 && streq(argv[1], "show")) return cmd_show(argv[2]);
    if (argc == 5 && streq(argv[1], "showfiles")) return cmd_showfiles(argv[2], argv[3], argv[4]);
    if (argc >= 6 && streq(argv[1], "plan")) return cmd_plan((int)argc, argv);
    if (argc >= 4 && streq(argv[1], "write")) return cmd_write(argv[2], argv[3], argc >= 5 ? argv[4] : 0);
    out("klimt_gpt v0.2\n  show <dev|image>\n  showfiles <primary.bin> <backup.bin> <total_lbas>\n"
        "  plan <dev|image> <outdir> <new_entry_count> shrink:<n>:<last> add:<n>:<first>:<last>:<EF00|0C01|0700>:<name> diskguid:random ...\n"
        "  write <dev> <outdir> --yes\n");
    return 1;
}
