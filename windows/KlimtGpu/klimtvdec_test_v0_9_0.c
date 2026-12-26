// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 Ko_KO_CHICKEN
/*
  klimtvdec_test_v0_9_0 - hardware video decoder of klimt under Windows: test and simple player (pIMP).

    klimtvdec_test_v0_9_0.exe info                 is the decoder there, what did the UEFI part say
    klimtvdec_test_v0_9_0.exe test [clips.bin ..]  decodes the test clips; every plain picture is compared with the PC's
    klimtvdec_test_v0_9_0.exe play file [seconds]  shows a video in a window (.ivf with VP9 or AV1, or a clips.bin)

  Everything printed also goes to klimtvdec_test_v0_9_0.txt next to the program, written through to the disk line by
  line, so the last line survives when the phone freezes.  No administrator rights needed.
  Talks to KlimtGpu.sys with D3DKMTEscape code 5 (klimtvdec_v0_9_0.h).
*/
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winternl.h>
#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <d3dkmthk.h>
#include "klimtvdec_v0_9_0.h"
#include "klimtvdec_split_v0_9_0.h"

#define KG_UMD_MAGIC    0x504C474BUL            /* "KGLP" */
#define KGES_MAGIC      0x5345474BUL            /* 'KGES' */
#ifndef KVT_REP_BIG
#define KVT_REP_BIG     10                      /* 8K clips: 240 pictures for a speed */
#define KVT_REP_SMALL   40
#endif
#define CLIP_MAGIC      0x3143564BUL            /* "KVC1" */

typedef struct { ULONG Magic, Version, GpuId, ShaderPresentLo, SelfTestResult, RunState, VaBits, Flags; } KG_UMD_INFO;
typedef struct { char Name[16]; UINT32 Codec, W, H, N, OfsIdx, OfsHash, DataLen, Rsv; } CLIP;

typedef NTSTATUS (APIENTRY *PFN_ENUM2)(D3DKMT_ENUMADAPTERS2 *);
typedef NTSTATUS (APIENTRY *PFN_QAI)(D3DKMT_QUERYADAPTERINFO *);
typedef NTSTATUS (APIENTRY *PFN_CLOSEADAPTER)(D3DKMT_CLOSEADAPTER *);
typedef NTSTATUS (APIENTRY *PFN_CREATEDEVICE)(D3DKMT_CREATEDEVICE *);
typedef NTSTATUS (APIENTRY *PFN_DESTROYDEVICE)(D3DKMT_DESTROYDEVICE *);
typedef NTSTATUS (APIENTRY *PFN_ESCAPE)(D3DKMT_ESCAPE *);

static struct {
    PFN_ENUM2 Enum2; PFN_QAI Qai; PFN_CLOSEADAPTER CloseAdapter;
    PFN_CREATEDEVICE CreateDevice; PFN_DESTROYDEVICE DestroyDevice; PFN_ESCAPE Escape;
} K;

static HANDLE        gLog = INVALID_HANDLE_VALUE;
static D3DKMT_HANDLE gAdapter, gDevice;
static ULONG         gDriver;
static KV_ESC        E;
static LARGE_INTEGER gQpf;
static int           gBad;

static void Out(const char *Fmt, ...)
{
    char    B[1200];
    va_list A;
    int     n;
    DWORD   w;

    va_start(A, Fmt);
    n = vsnprintf(B, sizeof(B), Fmt, A);
    va_end(A);
    if (n < 0 || n >= (int)sizeof(B)) {
        n = (int)strlen(B);
    }
    fwrite(B, 1, (size_t)n, stdout);
    fflush(stdout);
    if (gLog != INVALID_HANDLE_VALUE) {
        WriteFile(gLog, B, (DWORD)n, &w, NULL);
        FlushFileBuffers(gLog);
    }
}

static double Now(void)                                  /* seconds */
{
    LARGE_INTEGER C;

    QueryPerformanceCounter(&C);
    return (double)C.QuadPart / (double)gQpf.QuadPart;
}

static const char *StatusText(UINT32 S)
{
    switch (S) {
    case KV_OK:           return "ok";
    case KV_AGAIN:        return "nothing yet";
    case KV_END:          return "end of the video";
    case KV_E_NOT_OPEN:   return "decoder not opened by this program";
    case KV_E_BUSY:       return "another program is using the decoder";
    case KV_E_ARG:        return "bad request";
    case KV_E_NO_HANDOFF: return "the UEFI image of this start has no KlimtVcpDxe: flash the image that build_klimt_vd1.cmd makes";
    case KV_E_UEFI:       return "KlimtVcpDxe could not start the decoder's cores (see the log below)";
    case KV_E_DEAD:       return "the decoder's firmware has stopped; restart the phone to use it again";
    case KV_E_DECODER:    return "the decoder gave up on this video";
    case KV_E_MEMORY:     return "not enough memory";
    case KV_E_USER:       return "bad memory address";
    case KV_E_OFF:        return "switched off (Parameters\\VdecMode = 0)";
    case KV_E_TOO_BIG:    return "compressed picture too big";
    default:              return "?";
    }
}

static const char *CodecName(UINT32 C)
{
    return C == KV_VP9 ? "VP9" : C == KV_AV1 ? "AV1" : C == KV_HEVC ? "HEVC" : C == KV_H264 ? "H.264" : "?";
}

/* ---------------------------------------------------------------- driver */
static int Load(void)
{
    HMODULE G = LoadLibraryW(L"gdi32.dll");

    if (G == NULL) {
        return 0;
    }
#define L_(f, n) (*(FARPROC *)&K.f = GetProcAddress(G, n), K.f != NULL)
    return L_(Enum2, "D3DKMTEnumAdapters2") && L_(Qai, "D3DKMTQueryAdapterInfo") &&
           L_(CloseAdapter, "D3DKMTCloseAdapter") && L_(CreateDevice, "D3DKMTCreateDevice") &&
           L_(DestroyDevice, "D3DKMTDestroyDevice") && L_(Escape, "D3DKMTEscape");
#undef L_
}

static int DriverOpen(void)
{
    static D3DKMT_ADAPTERINFO Ad[64];
    D3DKMT_ENUMADAPTERS2      En;
    D3DKMT_CREATEDEVICE       D;
    NTSTATUS                  St;
    ULONG                     i;

    memset(&En, 0, sizeof(En));
    En.NumAdapters = 64;
    En.pAdapters   = Ad;
    St = K.Enum2(&En);
    if (St < 0) {
        Out("D3DKMTEnumAdapters2 failed 0x%08lX\n", (unsigned long)St);
        return 0;
    }
    for (i = 0; i < En.NumAdapters; i++) {
        D3DKMT_QUERYADAPTERINFO Q;
        KG_UMD_INFO             U;
        D3DKMT_CLOSEADAPTER     C;

        memset(&U, 0, sizeof(U));
        memset(&Q, 0, sizeof(Q));
        Q.hAdapter              = Ad[i].hAdapter;
        Q.Type                  = KMTQAITYPE_UMDRIVERPRIVATE;
        Q.pPrivateDriverData    = &U;
        Q.PrivateDriverDataSize = sizeof(U);
        if (gAdapter == 0 && K.Qai(&Q) >= 0 && U.Magic == KG_UMD_MAGIC) {
            gAdapter = Ad[i].hAdapter;
            gDriver  = U.Version;
            continue;
        }
        memset(&C, 0, sizeof(C));
        C.hAdapter = Ad[i].hAdapter;
        (void)K.CloseAdapter(&C);
    }
    if (gAdapter == 0) {
        Out("KlimtGpu is not running (no adapter of this driver found)\n");
        return 0;
    }
    if (gDriver < 0x900) {
        Out("KlimtGpu v0.%lX.%lX is running; the video decoder needs v0.9.0 or newer\n", gDriver >> 8, (gDriver >> 4) & 15);
        return 0;
    }
    memset(&D, 0, sizeof(D));
    D.hAdapter = gAdapter;
    St = K.CreateDevice(&D);
    if (St < 0) {
        Out("D3DKMTCreateDevice failed 0x%08lX\n", (unsigned long)St);
        return 0;
    }
    gDevice = D.hDevice;
    return 1;
}

static void DriverClose(void)
{
    if (gDevice != 0) {
        D3DKMT_DESTROYDEVICE D;

        memset(&D, 0, sizeof(D));
        D.hDevice = gDevice;
        (void)K.DestroyDevice(&D);
        gDevice = 0;
    }
    if (gAdapter != 0) {
        D3DKMT_CLOSEADAPTER C;

        memset(&C, 0, sizeof(C));
        C.hAdapter = gAdapter;
        (void)K.CloseAdapter(&C);
        gAdapter = 0;
    }
}

/* One call; the request is in E.  The driver's own status, or 0xFFFFFFFF when Windows refused the call. */
static UINT32 Call(UINT32 Op)
{
    D3DKMT_ESCAPE X;
    NTSTATUS      St;

    E.Magic = KGES_MAGIC;
    E.Code  = KV_CODE;
    E.Op    = Op;
    memset(&X, 0, sizeof(X));
    X.hAdapter              = gAdapter;
    X.hDevice               = gDevice;
    X.Type                  = D3DKMT_ESCAPE_DRIVERPRIVATE;
    X.pPrivateDriverData    = &E;
    X.PrivateDriverDataSize = sizeof(E);
    St = K.Escape(&X);
    if (St < 0) {
        Out("D3DKMTEscape (video, op %u) failed 0x%08lX\n", Op, (unsigned long)St);
        E.Status = 0xFFFFFFFFU;
        E.Error  = (INT32)St;
    }
    return E.Status;
}

static void DriverLog(UINT32 From)
{
    static char B[0x40001];
    UINT32      At, n;
    char       *p, *q;

    E.Offset   = From;
    E.UserPtr  = (UINT64)(ULONG_PTR)B;
    E.UserSize = sizeof(B) - 1;
    if (Call(KV_OP_LOG) != KV_OK) {
        return;
    }
    n    = E.UserSize;
    B[n] = 0;
    for (p = B, At = 0; At < n; p = q + 1, At = (UINT32)(p - B)) {
        q = strchr(p, '\n');
        if (q == NULL) {
            q = B + n;
        }
        Out("    %.*s\n", (int)(q - p > 0 && q[-1] == '\r' ? q - p - 1 : q - p), p);
    }
}

static UINT32 Info(void)
{
    UINT32 r;

    memset(&E, 0, sizeof(E));
    r = Call(KV_OP_INFO);
    Out("KlimtGpu v0.%lX.%lX, video decoder: %s\n", gDriver >> 8, (gDriver >> 4) & 15, StatusText(r));
    if (r == KV_OK || r == KV_E_UEFI) {
        Out("UEFI part (KlimtVcpDxe): result %u, took %u ms\n", E.UefiStatus, E.UefiUs / 1000);
    }
    return r;
}

/* ---------------------------------------------------------------- a source of compressed pictures */
typedef struct {
    BYTE        *File;
    UINT32       Size;
    UINT32       Codec, W, H, Rate, N;
    char         Name[32];
    const CLIP  *Clip;                                    /* from a clips.bin, else NULL */
    UINT32      *PktOfs, *PktLen;                         /* packets */
    /* reading */
    UINT32       At;                                      /* packet number, runs on over repeats */
    unsigned     Ofs[KV_MAX_PIECES], Len[KV_MAX_PIECES], Pieces, Piece;
} SRC;

static UINT32 G32(const BYTE *P)
{
    return P[0] | (UINT32)P[1] << 8 | (UINT32)P[2] << 16 | (UINT32)P[3] << 24;
}

static BYTE *ReadAll(const char *Name, UINT32 *Size)
{
    HANDLE        H = CreateFileA(Name, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    LARGE_INTEGER L;
    BYTE         *B;
    DWORD         n;

    if (H == INVALID_HANDLE_VALUE) {
        return NULL;
    }
    if (!GetFileSizeEx(H, &L) || L.QuadPart < 64 || L.QuadPart > 0x7FF00000) {
        CloseHandle(H);
        return NULL;
    }
    B = (BYTE *)malloc((size_t)L.QuadPart + 64);
    if (B != NULL && (!ReadFile(H, B, (DWORD)L.QuadPart, &n, NULL) || n != (DWORD)L.QuadPart)) {
        free(B);
        B = NULL;
    }
    CloseHandle(H);
    *Size = (UINT32)L.QuadPart;
    return B;
}

static int SrcClip(SRC *S, BYTE *File, UINT32 Size, UINT32 Which)
{
    const CLIP *C;
    UINT32      i;

    memset(S, 0, sizeof(*S));
    if (Size < 8 || G32(File) != CLIP_MAGIC || Which >= G32(File + 4) || 8 + (Which + 1) * sizeof(CLIP) > Size) {
        return 0;
    }
    C = (const CLIP *)(File + 8) + Which;
    if (C->N == 0 || C->N > 10000 || C->OfsIdx > Size || C->N * 8 > Size - C->OfsIdx || C->OfsHash > Size ||
        C->N * 16 > Size - C->OfsHash) {
        return 0;
    }
    S->File   = File;
    S->Size   = Size;
    S->Clip   = C;
    S->Codec  = C->Codec;
    S->W      = C->W;
    S->H      = C->H;
    S->N      = C->N;
    S->Rate   = 60;
    S->PktOfs = (UINT32 *)malloc(C->N * 4);
    S->PktLen = (UINT32 *)malloc(C->N * 4);
    snprintf(S->Name, sizeof(S->Name), "%.15s", C->Name);
    if (S->PktOfs == NULL || S->PktLen == NULL) {
        return 0;
    }
    for (i = 0; i < C->N; i++) {
        S->PktOfs[i] = G32(File + C->OfsIdx + 8 * i);
        S->PktLen[i] = G32(File + C->OfsIdx + 8 * i + 4);
        if (S->PktOfs[i] > Size || S->PktLen[i] > Size - S->PktOfs[i] || S->PktLen[i] == 0) {
            return 0;
        }
    }
    return 1;
}

static int SrcIvf(SRC *S, BYTE *File, UINT32 Size)
{
    UINT32 At, n, Max, Num, Den;

    memset(S, 0, sizeof(*S));
    if (Size < 44 || memcmp(File, "DKIF", 4) != 0) {
        return 0;
    }
    S->Codec = memcmp(File + 8, "VP90", 4) == 0 ? KV_VP9 : memcmp(File + 8, "AV01", 4) == 0 ? KV_AV1 : 0;
    if (S->Codec == 0) {
        Out("this .ivf holds %.4s; the player takes VP9 (VP90) and AV1 (AV01)\n", (const char *)File + 8);
        return 0;
    }
    S->File = File;
    S->Size = Size;
    S->W    = File[12] | File[13] << 8;
    S->H    = File[14] | File[15] << 8;
    snprintf(S->Name, sizeof(S->Name), "ivf");
    for (Max = 0, At = 32; At + 12 <= Size && G32(File + At) <= Size - At - 12; At += 12 + G32(File + At)) {
        Max++;
    }
    if (Max == 0) {
        return 0;
    }
    S->PktOfs = (UINT32 *)malloc(Max * 4);
    S->PktLen = (UINT32 *)malloc(Max * 4);
    if (S->PktOfs == NULL || S->PktLen == NULL) {
        return 0;
    }
    for (n = 0, At = 32; n < Max; At += 12 + G32(File + At)) {
        if (G32(File + At) != 0) {
            S->PktOfs[n]   = At + 12;
            S->PktLen[n++] = G32(File + At);
        } else {
            Max--;
        }
    }
    S->N = n;
    /* time base of the file and the time stamps of the first and last packet give the rate */
    Num = G32(File + 16);
    Den = G32(File + 20);
    S->Rate = 60;
    if (n > 1 && Den != 0) {
        double T0 = (double)G32(File + S->PktOfs[0] - 8), T1 = (double)G32(File + S->PktOfs[n - 1] - 8);

        if (T1 > T0) {
            double Fps = (double)(n - 1) / ((T1 - T0) * (double)Den / (double)(Num != 0 ? Num : 1));

            if (Fps >= 5 && Fps <= 240) {
                S->Rate = (UINT32)(Fps + 0.5);
            }
        }
    }
    return n != 0;
}

/* Next single frame.  0 = damaged packet. */
static int SrcPeek(SRC *S, const BYTE **P, UINT32 *Len)
{
    UINT32 k = S->At % S->N;

    if (S->Piece == S->Pieces) {
        S->Pieces = KvSplit(S->Codec, S->File + S->PktOfs[k], S->PktLen[k], S->Ofs, S->Len);
        S->Piece  = 0;
        if (S->Pieces == 0) {
            return 0;
        }
    }
    *P   = S->File + S->PktOfs[k] + S->Ofs[S->Piece];
    *Len = S->Len[S->Piece];
    return 1;
}

static void SrcNext(SRC *S)
{
    if (++S->Piece == S->Pieces) {
        S->Piece = S->Pieces = 0;
        S->At++;
    }
}

/* ---------------------------------------------------------------- decoding */
static UINT64 Tile(UINT32 X, UINT32 Y, UINT32 Stride, UINT32 Th)      /* MM21: tiles 16 x 32 (luma), 16 x 16 (chroma) */
{
    return (UINT64)(Y / Th) * Stride * Th + (UINT64)(X / 16) * 16 * Th + (Y % Th) * 16 + (X % 16);
}

static UINT64 HashPlane(const BYTE *P, UINT32 W, UINT32 H, UINT32 Stride, UINT32 Th)
{
    UINT64 h = 0x9E3779B97F4A7C15ULL;
    UINT32 x, y;

    for (y = 0; y < H; y++) {
        for (x = 0; x + 16 <= W; x += 16) {
            const UINT64 *Q = (const UINT64 *)(const void *)(P + Tile(x, y, Stride, Th));

            h  = (h ^ Q[0]) * 0xFF51AFD7ED558CCDULL;
            h ^= h >> 32;
            h  = (h ^ Q[1]) * 0xC4CEB9FE1A85EC53ULL;
            h ^= h >> 29;
        }
    }
    return h;
}

static int OpenVideo(const SRC *S, UINT32 Flags)
{
    UINT32 r;
    double T0;

    memset(&E, 0, sizeof(E));
    E.Codec = S->Codec;
    E.Flags = Flags;
    E.Rate  = S->Rate;
    r = Call(KV_OP_OPEN);
    if (r != KV_OK) {
        Out("  open: %s\n", StatusText(r));
        return 0;
    }
    T0 = Now();
    while (Call(KV_OP_INFO) == KV_OK && E.State == KV_ST_STARTING && Now() - T0 < 10.0) {
        Sleep(1);
    }
    if (E.State != KV_ST_RUNNING) {
        Out("  the decoder did not get ready (state %u, error %d)\n", E.State, E.Error);
        return 0;
    }
    return 1;
}

typedef void (*PICTURE)(void *Ctx, UINT64 Index, UINT32 Pic);

typedef struct {
    UINT32 Got;
    int    Order, End;
    double Secs;                                          /* first SEND .. last picture */
    UINT32 Status;
} RUN;

/* Feeds Total packets and hands every finished picture to Fn (NULL = only counts).  Stop: may end it early. */
static void Decode(SRC *S, UINT32 Total, PICTURE Fn, void *Ctx, volatile LONG *Stop, RUN *R)
{
    const BYTE *P;
    UINT32      Len, r, Pic;
    UINT64      Last = 0, Cookie;
    int         Drain = 0;
    double      T0, TMove;

    memset(R, 0, sizeof(*R));
    R->Order = 1;
    S->At    = S->Piece = S->Pieces = 0;
    T0 = TMove = Now();
    for (;;) {
        if (Stop != NULL && *Stop != 0) {
            break;
        }
        if (S->At < Total) {
            if (!SrcPeek(S, &P, &Len)) {
                Out("  packet %u of the file is damaged\n", S->At);
                R->Status = KV_E_ARG;
                break;
            }
            E.UserPtr  = (UINT64)(ULONG_PTR)P;
            E.UserSize = Len;
            E.Cookie   = S->At;
            E.WaitMs   = 0;
            r = Call(KV_OP_SEND);
            if (r == KV_OK) {
                SrcNext(S);
                TMove = Now();
            } else if (r != KV_AGAIN) {
                R->Status = r;
                break;
            }
        } else if (!Drain) {
            Call(KV_OP_DRAIN);
            Drain = 1;
            r     = KV_AGAIN;
        } else {
            r = KV_AGAIN;
        }
        E.WaitMs = (r == KV_AGAIN) ? 10 : 0;              /* queue full or everything sent: wait for a picture */
        r = Call(KV_OP_RECV);
        if (r == KV_END) {
            R->End = 1;
            break;
        }
        if (r == KV_AGAIN) {
            if (Now() - TMove > 8.0) {
                Out("  nothing came for 8 seconds\n");
                R->Status = KV_E_DECODER;
                break;
            }
            continue;
        }
        if (r != KV_OK) {
            R->Status = r;
            break;
        }
        TMove  = Now();
        Pic    = E.Pic;
        Cookie = E.Cookie;
        if (R->Got != 0 && Cookie <= Last) {
            R->Order = 0;
        }
        Last = Cookie;
        R->Got++;
        R->Secs = TMove - T0;
        if (Fn != NULL) {
            Fn(Ctx, Cookie, Pic);
        }
        E.Pic = Pic;
        Call(KV_OP_RELEASE);
    }
}

typedef struct {
    const SRC *S;
    BYTE      *Buf;
    UINT32     BufSize, Right, Wrong, FirstWrong;
    double     Read;
} CHECK;

static int ReadPic(UINT32 Pic, BYTE **Buf, UINT32 *BufSize)
{
    UINT32 n = E.SizeY + E.SizeC;

    if (n == 0 || E.SizeC == 0 || (E.Layout & 8) != 0) {
        return 0;
    }
    if (*BufSize < n) {
        if (*Buf != NULL) {
            VirtualFree(*Buf, 0, MEM_RELEASE);
        }
        *Buf     = (BYTE *)VirtualAlloc(NULL, n, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        *BufSize = (*Buf != NULL) ? n : 0;
        if (*Buf == NULL) {
            return 0;
        }
    }
    E.Pic      = Pic;
    E.Offset   = 0;
    E.UserPtr  = (UINT64)(ULONG_PTR)*Buf;
    E.UserSize = n;
    return Call(KV_OP_READ) == KV_OK && E.UserSize == n;
}

static void CheckPic(void *Ctx, UINT64 Index, UINT32 Pic)
{
    CHECK      *C = (CHECK *)Ctx;
    const BYTE *H = C->S->File + C->S->Clip->OfsHash + 16 * (UINT32)(Index % C->S->N);
    UINT64      a, b;
    double      T0 = Now();
    int         Ok;

    Ok       = ReadPic(Pic, &C->Buf, &C->BufSize);
    C->Read += Now() - T0;
    if (Ok) {
        a  = HashPlane(C->Buf, C->S->W, C->S->H, E.BufW, 32);
        b  = HashPlane(C->Buf + E.SizeY, C->S->W, C->S->H / 2, E.BufW, 16);
        Ok = memcmp(&a, H, 8) == 0 && memcmp(&b, H + 8, 8) == 0;
    }
    if (Ok) {
        C->Right++;
    } else if (C->Wrong++ == 0) {
        C->FirstWrong = (UINT32)Index;
    }
}

/* Mode 0 = compressed format, speed; 1 = plain, speed; 2 = plain, every picture compared. */
static int TestClip(SRC *S, int Mode, UINT32 Repeat, char *Line, size_t LineSize)
{
    static const char *Kind[3] = { "compressed, speed", "plain, speed", "plain, compared" };
    RUN    R;
    CHECK  C;
    int    Ok;
    double Fps;

    Out("---- %s %ux%u %s, %s, %u pictures\n", S->Name, S->W, S->H, CodecName(S->Codec), Kind[Mode], S->N * Repeat);
    memset(&C, 0, sizeof(C));
    C.S = S;
    memset(&R, 0, sizeof(R));
    if (!OpenVideo(S, Mode == 0 ? 0 : KV_F_PLAIN)) {
        snprintf(Line, LineSize, "%-9s %-18s NOT STARTED: %s", S->Name, Kind[Mode], StatusText(E.Status));
        DriverLog(0);
        Call(KV_OP_CLOSE);
        return 0;
    }
    Decode(S, S->N * Repeat, Mode == 2 ? CheckPic : NULL, &C, NULL, &R);
    Call(KV_OP_INFO);
    Fps = R.Secs > 0 ? R.Got / R.Secs : 0;
    Ok  = R.End && R.Got == S->N * Repeat && R.Order && E.Error == 0 && (Mode != 2 || C.Right == R.Got);
    Out("  %u of %u pictures, order %s, error %d; %.1f per second, first stage %u us, clock %u MHz, buffers %u of %u, ready after %u ms\n",
        R.Got, S->N * Repeat, R.Order ? "right" : "WRONG", E.Error, Fps, E.EntropyUs, E.ClockMhz, E.Pics, E.PicsWanted,
        E.PowerUs / 1000);
    if (Mode == 2) {
        Out("  identical to the PC's decoder: %u, different: %u%s; copying one picture takes %.1f ms\n", C.Right, C.Wrong,
            C.Wrong != 0 ? " <<<" : "", R.Got != 0 ? C.Read * 1000 / R.Got : 0.0);
        if (C.Wrong != 0) {
            Out("  first wrong picture: %u\n", C.FirstWrong);
        }
    }
    if (R.Status != 0) {
        Out("  stopped: %s\n", StatusText(R.Status));
    }
    Call(KV_OP_CLOSE);
    if (!Ok) {
        DriverLog(0);
    }
    if (C.Buf != NULL) {
        VirtualFree(C.Buf, 0, MEM_RELEASE);
    }
    if (Mode == 2) {
        snprintf(Line, LineSize, "%-9s %-18s %-4s identical %u/%u", S->Name, Kind[Mode], Ok ? "OK" : "BAD", C.Right, S->N * Repeat);
    } else {
        snprintf(Line, LineSize, "%-9s %-18s %-4s %6.1f fps  (%u pictures, %u MHz)", S->Name, Kind[Mode], Ok ? "OK" : "BAD", Fps, R.Got,
            E.ClockMhz);
    }
    return Ok;
}

static char gSum[64][160];
static int  gSums;

static int TestFile(const char *Name)
{
    BYTE  *B;
    UINT32 Size, i, n;
    int    m;
    SRC    S;

    B = ReadAll(Name, &Size);
    if (B == NULL || G32(B) != CLIP_MAGIC) {
        Out("%s: not found or not a clip file\n", Name);
        gBad++;
        return 0;
    }
    n = G32(B + 4);
    Out("== %s: %u clips\n", Name, n);
    for (i = 0; i < n && gSums < 60; i++) {
        if (!SrcClip(&S, B, Size, i)) {
            Out("clip %u is damaged\n", i);
            gBad++;
            continue;
        }
        for (m = 2; m >= 0; m--) {                        /* compared first, then the two speeds */
            UINT32 Rep = (m == 2) ? 1 : (S.W >= 3840 ? KVT_REP_BIG : KVT_REP_SMALL);

            if (!TestClip(&S, m, Rep, gSum[gSums++], sizeof(gSum[0]))) {
                gBad++;
            }
            if (Info() == KV_E_DEAD) {
                Out("the rest is skipped\n");
                return 0;
            }
        }
    }
    return 1;
}

/* the clip files next to the program and in the root of every drive */
static int FindFile_(const char *Name, char *Path, size_t PathSize)
{
    char  Dir[MAX_PATH], *p;
    DWORD Mask;
    int   d;

    GetModuleFileNameA(NULL, Dir, sizeof(Dir));
    p = strrchr(Dir, '\\');
    if (p != NULL) {
        *p = 0;
    }
    snprintf(Path, PathSize, "%s\\%s", Dir, Name);
    if (GetFileAttributesA(Path) != INVALID_FILE_ATTRIBUTES) {
        return 1;
    }
    Mask = GetLogicalDrives();
    SetErrorMode(SEM_FAILCRITICALERRORS);
    for (d = 2; d < 26; d++) {
        if (Mask >> d & 1) {
            snprintf(Path, PathSize, "%c:\\%s", 'A' + d, Name);
            if (GetFileAttributesA(Path) != INVALID_FILE_ATTRIBUTES) {
                return 1;
            }
        }
    }
    return 0;
}

/* ---------------------------------------------------------------- player */
typedef struct {
    HWND        Wnd;
    UINT32      W, H;                                     /* window picture */
    UINT32     *Rgb;
    BYTE       *Buf;
    UINT32      BufSize;
    UINT32     *Tx;                                       /* byte position of every column inside a tile row, luma */
    UINT32     *Tc;                                       /* the same for the Cb byte */
    const SRC  *S;
    double      T0, TTitle, TEnd, Copy, Conv;
    UINT32      Shown, Late, TitleShown;
    volatile LONG Stop;
} PLAY;

static PLAY gPlay;

static LRESULT CALLBACK WndProc(HWND Wnd, UINT M, WPARAM W, LPARAM L)
{
    if (M == WM_CLOSE || M == WM_DESTROY || (M == WM_KEYDOWN && W == VK_ESCAPE)) {
        gPlay.Stop = 1;
        return 0;
    }
    return DefWindowProcW(Wnd, M, W, L);
}

static BYTE Clip8(int V)
{
    return (BYTE)(V < 0 ? 0 : V > 255 ? 255 : V);
}

static void Convert(PLAY *P)                              /* nearest pixel, BT.709 video range */
{
    UINT32 x, y, Sy, Bw = E.BufW;
    const BYTE *Y = P->Buf, *C = P->Buf + E.SizeY;

    for (y = 0; y < P->H; y++) {
        const BYTE *Ry, *Rc;
        UINT32     *D = P->Rgb + (size_t)y * P->W;

        Sy = (UINT32)((UINT64)y * P->S->H / P->H);
        Ry = Y + (UINT64)(Sy / 32) * Bw * 32 + (Sy % 32) * 16;
        Rc = C + (UINT64)(Sy / 2 / 16) * Bw * 16 + (Sy / 2 % 16) * 16;
        for (x = 0; x < P->W; x++) {
            int L = 1192 * (Ry[P->Tx[x]] - 16), Cb = Rc[P->Tc[x]] - 128, Cr = Rc[P->Tc[x] + 1] - 128;

            D[x] = (UINT32)Clip8((L + 1836 * Cr + 512) >> 10) << 16 | (UINT32)Clip8((L - 218 * Cb - 546 * Cr + 512) >> 10) << 8 |
                   Clip8((L + 2163 * Cb + 512) >> 10);
        }
    }
}

static void ShowPic(void *Ctx, UINT64 Index, UINT32 Pic)
{
    PLAY       *P = (PLAY *)Ctx;
    MSG         M;
    HDC         Dc;
    BITMAPINFO  Bi;
    double      T, Due, T1;
    char        Title[200];
    UINT32      Clock, Stage;

    while (PeekMessageW(&M, NULL, 0, 0, PM_REMOVE)) {
        TranslateMessage(&M);
        DispatchMessageW(&M);
    }
    T = Now();
    if (P->Shown + P->Late == 0) {
        P->T0 = T - (double)Index / P->S->Rate;
        P->TTitle = T;
    }
    if (P->TEnd > 0 && T - P->T0 > P->TEnd) {
        P->Stop = 1;
        return;
    }
    Due = P->T0 + (double)Index / P->S->Rate;
    if (T > Due + 0.1) {                                  /* too late: leave this picture out and catch up */
        P->Late++;
        if (T > Due + 1.0) {
            P->T0 = T - (double)Index / P->S->Rate;
        }
        return;
    }
    Clock = E.ClockMhz;
    Stage = E.EntropyUs;
    T1    = Now();
    if (!ReadPic(Pic, &P->Buf, &P->BufSize)) {
        return;
    }
    P->Copy += Now() - T1;
    if (P->Tx[P->W - 1] == 0) {
        UINT32 x, Sx;

        for (x = 0; x < P->W; x++) {
            Sx       = (UINT32)((UINT64)x * P->S->W / P->W);
            P->Tx[x] = Sx / 16 * 16 * 32 + Sx % 16;
            Sx      &= ~1U;
            P->Tc[x] = Sx / 16 * 16 * 16 + Sx % 16;
        }
    }
    T1 = Now();
    Convert(P);
    P->Conv += Now() - T1;
    while ((T = Due - Now()) > 0) {
        Sleep(T > 0.003 ? 1 : 0);
    }
    memset(&Bi, 0, sizeof(Bi));
    Bi.bmiHeader.biSize     = sizeof(Bi.bmiHeader);
    Bi.bmiHeader.biWidth    = (LONG)P->W;
    Bi.bmiHeader.biHeight   = -(LONG)P->H;
    Bi.bmiHeader.biPlanes   = 1;
    Bi.bmiHeader.biBitCount = 32;
    Dc = GetDC(P->Wnd);
    SetDIBitsToDevice(Dc, 0, 0, P->W, P->H, 0, 0, 0, P->H, P->Rgb, &Bi, DIB_RGB_COLORS);
    ReleaseDC(P->Wnd, Dc);
    P->Shown++;
    T = Now();
    if (T - P->TTitle >= 1.0) {
        snprintf(Title, sizeof(Title), "%s %ux%u  %.1f fps on the screen  (video %u fps, left out %u, decoder %u MHz, first stage %.1f ms)",
            CodecName(P->S->Codec), P->S->W, P->S->H, (P->Shown - P->TitleShown) / (T - P->TTitle), P->S->Rate, P->Late, Clock, Stage / 1000.0);
        SetWindowTextA(P->Wnd, Title);
        P->TTitle     = T;
        P->TitleShown = P->Shown;
    }
}

static int Play(const char *Name, UINT32 Which, int Seconds)
{
    BYTE     *B;
    UINT32    Size;
    SRC       S;
    RUN       R;
    WNDCLASSW C;
    RECT      Rc;
    int       Ok;
    UINT32    Sw, Sh;

    B = ReadAll(Name, &Size);
    if (B == NULL) {
        Out("cannot read %s\n", Name);
        return 0;
    }
    if (!(G32(B) == CLIP_MAGIC ? SrcClip(&S, B, Size, Which) : SrcIvf(&S, B, Size))) {
        Out("%s: not a video this player understands (.ivf with VP9 or AV1)\n", Name);
        return 0;
    }
    Out("---- play %s: %s %ux%u, %u packets, %u pictures per second\n", Name, CodecName(S.Codec), S.W, S.H, S.N, S.Rate);
    if (S.W == 0 || S.H == 0) {
        return 0;
    }
    memset((void *)&gPlay, 0, sizeof(gPlay));
    Sw = (UINT32)GetSystemMetrics(SM_CXSCREEN);
    Sh = (UINT32)GetSystemMetrics(SM_CYSCREEN);
    gPlay.W = S.W;
    gPlay.H = S.H;
    if (gPlay.W > Sw * 95 / 100) {
        gPlay.W = Sw * 95 / 100;
        gPlay.H = (UINT32)((UINT64)S.H * gPlay.W / S.W);
    }
    if (gPlay.H > Sh * 80 / 100) {
        gPlay.H = Sh * 80 / 100;
        gPlay.W = (UINT32)((UINT64)S.W * gPlay.H / S.H);
    }
    if (gPlay.W < 17 || gPlay.H < 2) {
        return 0;
    }
    gPlay.S    = &S;
    gPlay.TEnd = Seconds;
    gPlay.Rgb  = (UINT32 *)malloc((size_t)gPlay.W * gPlay.H * 4);
    gPlay.Tx   = (UINT32 *)calloc(gPlay.W, 4);
    gPlay.Tc   = (UINT32 *)calloc(gPlay.W, 4);
    if (gPlay.Rgb == NULL || gPlay.Tx == NULL || gPlay.Tc == NULL) {
        return 0;
    }
    memset(&C, 0, sizeof(C));
    C.lpfnWndProc   = WndProc;
    C.hInstance     = GetModuleHandleW(NULL);
    C.lpszClassName = L"klimtvdec";
    C.hCursor       = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    C.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
    RegisterClassW(&C);
    Rc.left = Rc.top = 0;
    Rc.right  = (LONG)gPlay.W;
    Rc.bottom = (LONG)gPlay.H;
    AdjustWindowRect(&Rc, WS_OVERLAPPEDWINDOW & ~(WS_THICKFRAME | WS_MAXIMIZEBOX), FALSE);
    gPlay.Wnd = CreateWindowExW(0, C.lpszClassName, L"klimt video decoder", (WS_OVERLAPPEDWINDOW & ~(WS_THICKFRAME | WS_MAXIMIZEBOX)) | WS_VISIBLE,
        0, 0, Rc.right - Rc.left, Rc.bottom - Rc.top, NULL, NULL, C.hInstance, NULL);
    if (gPlay.Wnd == NULL) {
        Out("no window\n");
        return 0;
    }
    if (!OpenVideo(&S, KV_F_PLAIN)) {
        DriverLog(0);
        return 0;
    }
    Decode(&S, S.N > 600 ? S.N : (600 / S.N + 1) * S.N * 20, ShowPic, (void *)&gPlay, &gPlay.Stop, &R);
    Call(KV_OP_INFO);
    Ok = (R.Status == 0) && E.Error == 0;
    Out("  %u pictures decoded, %u shown, %u left out because they were late; %.1f on the screen per second\n", R.Got, gPlay.Shown, gPlay.Late,
        R.Secs > 0 ? gPlay.Shown / R.Secs : 0.0);
    if (gPlay.Shown != 0) {
        Out("  one picture: copy %.1f ms, convert to the window %.1f ms; decoder first stage %.1f ms, %u MHz\n", gPlay.Copy * 1000 / gPlay.Shown,
            gPlay.Conv * 1000 / gPlay.Shown, E.EntropyUs / 1000.0, E.ClockMhz);
    }
    if (R.Status != 0) {
        Out("  stopped: %s, error %d\n", StatusText(R.Status), E.Error);
    }
    Call(KV_OP_CLOSE);
    if (!Ok) {
        DriverLog(0);
    }
    DestroyWindow(gPlay.Wnd);
    return Ok;
}

int main(int argc, char **argv)
{
    char       Path[MAX_PATH], *p;
    SYSTEMTIME T;
    int        i, r = 1;

    QueryPerformanceFrequency(&gQpf);
    GetModuleFileNameA(NULL, Path, sizeof(Path) - 8);
    p = strrchr(Path, '.');
    if (p != NULL) {
        strcpy(p, ".txt");
        gLog = CreateFileA(Path, FILE_APPEND_DATA, FILE_SHARE_READ, NULL, OPEN_ALWAYS, FILE_FLAG_WRITE_THROUGH, NULL);
    }
    GetLocalTime(&T);
    Out("\n==== klimtvdec_test v0.9.0  %04u-%02u-%02u %02u:%02u:%02u\n", T.wYear, T.wMonth, T.wDay, T.wHour, T.wMinute, T.wSecond);
    if (!Load()) {
        Out("this Windows has no D3DKMT functions in gdi32.dll\n");
    }
    if (K.Escape == NULL || !DriverOpen()) {
        Out("RESULT: the driver cannot be used\n");
        return 2;
    }
    if (Info() != KV_OK) {
        DriverLog(0);
        Out("RESULT: no video decoder\n");
        DriverClose();
        return 3;
    }
    if (argc >= 3 && _stricmp(argv[1], "play") == 0) {
        UINT32 Which = 0;

        strncpy(Path, argv[2], sizeof(Path) - 1);
        Path[sizeof(Path) - 1] = 0;
        p = strrchr(Path, '#');                           /* clips.bin#1 = second clip */
        if (p != NULL && p[1] >= '0' && p[1] <= '9' && GetFileAttributesA(Path) == INVALID_FILE_ATTRIBUTES) {
            Which = (UINT32)atoi(p + 1);
            *p    = 0;
        }
        if (strchr(Path, '\\') == NULL && strchr(Path, ':') == NULL && GetFileAttributesA(Path) == INVALID_FILE_ATTRIBUTES) {
            char Found[MAX_PATH];

            if (FindFile_(Path, Found, sizeof(Found))) {
                strcpy(Path, Found);
            }
        }
        r = Play(Path, Which, argc >= 4 ? atoi(argv[3]) : 0) ? 0 : 1;
    } else if (argc >= 2 && _stricmp(argv[1], "info") == 0) {
        DriverLog(0);
        r = 0;
    } else {
        if (argc >= 3) {
            for (i = 2; i < argc; i++) {
                if (!TestFile(argv[i])) {
                    break;
                }
            }
        } else {
            if (!FindFile_("klimtvdec_small.bin", Path, sizeof(Path))) {
                Out("klimtvdec_small.bin is not next to the program\n");
                gBad++;
            } else if (TestFile(Path)) {
                if (FindFile_("vcp5_8k.bin", Path, sizeof(Path))) {
                    TestFile(Path);
                } else {
                    Out("vcp5_8k.bin not found on any drive: the 8K part is skipped\n");
                }
            }
        }
        Out("\n================ SUMMARY\n");
        for (i = 0; i < gSums; i++) {
            Out("%s\n", gSum[i]);
        }
        Out("RESULT: %s\n", gBad == 0 ? "ALL GOOD" : "something is wrong, see above");
        r = gBad == 0 ? 0 : 1;
    }
    DriverClose();
    return r;
}
