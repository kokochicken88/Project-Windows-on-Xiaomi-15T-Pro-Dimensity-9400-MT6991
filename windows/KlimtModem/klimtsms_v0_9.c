// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2027 Ko_KO_CHICKEN
/*
 * klimtsms_v0_9.c - a small window for SMS over the klimt modem driver: shows what arrived, sends one SMS per press.
 *
 * 號碼與內容只在這個視窗、驅動與手機上的 sms_in.txt 裡，不寫進記錄檔。
 * 任何號碼都不擋（緊急號碼也一樣）；只有按下「傳送」再按「是」才會送，一次一則。
 */
#define UNICODE
#define _UNICODE
#include <windows.h>
#include <winioctl.h>
#include <stdio.h>
#include <wchar.h>
#include "KlimtModemCtl_v0_9.h"
#include "KlimtSmsPdu_v0_9.h"

#define ID_TO     101
#define ID_TEXT   102
#define ID_SEND   103
#define ID_LIST   104
#define ID_STATE  105
#define SHOW_MAX  200

static HWND     mWnd, mTo, mText, mSend, mList, mState, mL1, mL2, mL3;
static HFONT    mFont;
static UINT     mTxId = 0;                         // 這個視窗送出去、還沒有結果的那一則
static ULONGLONG mSeen = (ULONGLONG)-1;
static WCHAR    mLast[512];

static int D(int v)
{
    return MulDiv(v, (int)GetDpiForWindow(mWnd), 96);
}

static BOOL Ask(DWORD code, void *in, DWORD inLen, void *out, DWORD outLen)
{
    DWORD  n = 0, e;
    BOOL   ok;
    HANDLE h = CreateFileW(L"\\\\.\\KlimtModemCtl", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);

    if (h == INVALID_HANDLE_VALUE) {
        return FALSE;
    }
    ok = DeviceIoControl(h, code, in, inLen, out, outLen, &n, NULL) && n == outLen;
    e = GetLastError();
    CloseHandle(h);
    SetLastError(e);
    return ok;
}

static void Add(WCHAR *b, size_t max, size_t *n, const WCHAR *s)
{
    size_t k = wcslen(s);

    if (*n + k + 1 < max) {
        memcpy(b + *n, s, (k + 1) * sizeof(WCHAR));
        *n += k;
    }
}

/* 一模一樣的一則（連網路蓋的時間都相同）前面有過了：網路重送的，只顯示一次。 */
static BOOL Again(const char *b, const char *p, int len)
{
    const char *q;

    for (q = b; q + len < p; q++) {
        if ((q == b || q[-1] == '\n') && q[len] == '\r' && memcmp(q + 2, p + 2, (size_t)len - 2) == 0) {
            return TRUE;
        }
    }
    return FALSE;
}

/* 簡訊檔有變才重讀。最新的在最上面；長簡訊把各段接起來。 */
static void LoadInbox(void)
{
    static SMS_IN  m[SHOW_MAX];
    static BYTE    used[SHOW_MAX];
    WCHAR          path[MAX_PATH];
    LARGE_INTEGER  size, zero;
    HANDLE         h;
    char           *b, *p, *e;
    WCHAR          *o, w[64];
    DWORD          got = 0;
    size_t         n = 0;
    const size_t   max = SHOW_MAX * 420 + 64;
    int            cnt = 0, i, k, part, len;

    if (GetWindowsDirectoryW(path, MAX_PATH - 40) == 0) {
        return;
    }
    wcscat_s(path, MAX_PATH, L"\\KlimtModem\\sms\\sms_in.txt");
    h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        if (mSeen != 0) {
            mSeen = 0;
            SetWindowTextW(mList, L"（還沒有收到簡訊）");
        }
        return;
    }
    if (!GetFileSizeEx(h, &size) || (ULONGLONG)size.QuadPart == mSeen) {
        CloseHandle(h);
        return;
    }
    mSeen = (ULONGLONG)size.QuadPart;
    zero.QuadPart = (size.QuadPart > 400 * SHOW_MAX) ? size.QuadPart - 400 * SHOW_MAX : 0;
    SetFilePointerEx(h, zero, NULL, FILE_BEGIN);
    b = (char *)HeapAlloc(GetProcessHeap(), 0, 400 * SHOW_MAX + 1);
    o = (WCHAR *)HeapAlloc(GetProcessHeap(), 0, max * sizeof(WCHAR));
    if (b == NULL || o == NULL || !ReadFile(h, b, 400 * SHOW_MAX, &got, NULL)) {
        got = 0;
    }
    CloseHandle(h);
    if (b != NULL && o != NULL) {
        b[got] = 0;
        o[0] = 0;
        for (p = b; *p != 0; p = e) {
            for (e = p; *e != 0 && *e != '\r' && *e != '\n'; e++) {
            }
            len = (int)(e - p);
            if (len > 2 && p[1] == ' ' && p[0] >= '1' && p[0] <= '3') {
                if (cnt == SHOW_MAX) {
                    memmove(m, m + 1, sizeof(m[0]) * (SHOW_MAX - 1));
                    cnt--;
                }
                if (!Again(b, p, len) && SmsDecode(p + 2, len - 2, &m[cnt])) {
                    cnt++;
                }
            }
            while (*e == '\r' || *e == '\n') {
                e++;
            }
        }
        memset(used, 0, sizeof(used));
        for (i = cnt - 1; i >= 0; i--) {
            if (used[i]) {
                continue;
            }
            Add(o, max, &n, (const WCHAR *)m[i].From);
            Add(o, max, &n, L"    ");
            Add(o, max, &n, (const WCHAR *)m[i].Time);
            Add(o, max, &n, L"\r\n");
            if (m[i].Ref < 0) {
                Add(o, max, &n, (const WCHAR *)m[i].Text);
            } else {
                for (part = 1; part <= m[i].Parts; part++) {
                    for (k = i; k >= 0; k--) {
                        if (!used[k] && m[k].Ref == m[i].Ref && m[k].Parts == m[i].Parts && m[k].Part == part && wcscmp((const WCHAR *)m[k].From, (const WCHAR *)m[i].From) == 0) {
                            break;
                        }
                    }
                    if (k >= 0) {
                        Add(o, max, &n, (const WCHAR *)m[k].Text);
                        if (k != i) {
                            used[k] = 1;
                        }
                    } else {
                        swprintf_s(w, 64, L"[第 %d 段還沒到]", part);
                        Add(o, max, &n, w);
                    }
                }
            }
            used[i] = 1;
            Add(o, max, &n, L"\r\n\r\n");
        }
        SetWindowTextW(mList, n ? o : L"（還沒有收到簡訊）");
    }
    if (b != NULL) {
        HeapFree(GetProcessHeap(), 0, b);
    }
    if (o != NULL) {
        HeapFree(GetProcessHeap(), 0, o);
    }
}

static void ShowState(void)
{
    KMC_STATUS    s;
    WCHAR         w[512], r[160];
    static WCHAR  res[160] = L"";
    const WCHAR   *t;

    if (!Ask(IOCTL_KMC_STATUS, NULL, 0, &s, sizeof(s))) {
        t = (GetLastError() == ERROR_ACCESS_DENIED) ? L"需要系統管理員權限。" : L"驅動還沒接手數據機（剛開機要等約 20 秒，Mode 要是 2）。";
        swprintf_s(w, 512, L"%ls", t);
        EnableWindow(mSend, FALSE);
    } else {
        if (mTxId != 0 && s.TxId == mTxId) {
            r[0] = 0;
            switch (s.TxResult) {
            case KMC_TX_WAITING: wcscpy_s(res, 160, L"等數據機有空…"); break;
            case KMC_TX_SENDING: wcscpy_s(res, 160, L"傳送中…"); break;
            case KMC_TX_SENT:    wcscpy_s(res, 160, L"已送出，電信網路收下了。"); mTxId = 0; break;
            case KMC_TX_FAILED:
                swprintf_s(r, 160, s.TxError ? L"沒有送出去（代碼 %u）。" : L"沒有送出去。", s.TxError);
                wcscpy_s(res, 160, r);
                mTxId = 0;
                break;
            default:             wcscpy_s(res, 160, L"沒有回答：可能送了，也可能沒送。請看對方有沒有收到再決定要不要重送。"); mTxId = 0; break;
            }
        }
        if (!s.Service) {
            swprintf_s(w, 512, L"數據機服務沒有在跑。");
        } else {
            swprintf_s(w, 512, L"4G：%ls　上網：%ls　簡訊：%ls\r\nVoLTE（IMS）：%ls\r\n%ls",
                       (s.Reg4 == 1 || s.Reg4 == 5) ? L"已註冊" : L"沒有網路", s.Link ? L"通" : L"不通",
                       s.Sms == 2 ? L"可以收發" : s.Sms == 3 ? L"設定失敗" : L"準備中",
                       s.Ims == 3 ? ((s.ImsExt & 1) ? L"已註冊，有語音" : L"已註冊，沒有語音") : s.Ims == 2 ? L"連線開了，還沒註冊" : s.Ims == 1 ? L"還沒註冊" : L"關",
                       res);
        }
        EnableWindow(mSend, s.Service && s.Sms == 2 && mTxId == 0);
    }
    if (wcscmp(w, mLast) != 0) {
        wcscpy_s(mLast, 512, w);
        SetWindowTextW(mState, w);
    }
}

static void Send1(void)
{
    WCHAR     to[64], text[400], q[640];
    KMC_SEND  k;
    int       n;

    GetWindowTextW(mTo, to, 64);
    GetWindowTextW(mText, text, 400);
    /* 換行在簡訊裡是一個字 */
    {
        WCHAR *a = text, *b = text;
        for (; *a; a++) {
            if (*a != L'\r') {
                *b++ = *a;
            }
        }
        *b = 0;
    }
    memset(&k, 0, sizeof(k));
    n = SmsEncode((const SMS_CH *)to, (const SMS_CH *)text, k.Hex);
    if (n < 0) {
        MessageBoxW(mWnd, n == SMS_E_NUMBER ? L"號碼不對：只能有數字、+、*、#，最多 20 位。" : n == SMS_E_EMPTY ? L"還沒有寫內容。" : L"太長了：這一版一次只送一則（中文 70 字、純英數 160 字）。", L"klimt 簡訊", MB_OK | MB_ICONINFORMATION);
        return;
    }
    swprintf_s(q, 640, L"傳一則簡訊到 %ls？\r\n\r\n%ls\r\n\r\n會照你的電信方案計費。", to, text);
    if (MessageBoxW(mWnd, q, L"klimt 簡訊", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES) {
        return;
    }
    k.Size = sizeof(k);
    k.Id   = (GetTickCount() ^ (GetCurrentProcessId() << 16)) | 1;
    if (Ask(IOCTL_KMC_SEND, &k, sizeof(k), NULL, 0)) {
        mTxId = k.Id;
        EnableWindow(mSend, FALSE);
    } else {
        MessageBoxW(mWnd, L"驅動現在不能收（還沒準備好，或上一則還沒有結果）。這一則沒有送。", L"klimt 簡訊", MB_OK | MB_ICONWARNING);
    }
    SecureZeroMemory(&k.Hex, sizeof(k.Hex));
    ShowState();
}

static void Layout(void)
{
    RECT r;
    int  w, h, y, m = D(10), line = D(30), lab = D(22);

    GetClientRect(mWnd, &r);
    w = r.right - 2 * m;
    h = r.bottom;
    y = m;
    MoveWindow(mState, m, y, w, D(70), TRUE);          y += D(74);
    MoveWindow(mL1, m, y, w, lab, TRUE);               y += lab;
    MoveWindow(mTo, m, y, w, line, TRUE);              y += line + D(6);
    MoveWindow(mL2, m, y, w, lab, TRUE);               y += lab;
    MoveWindow(mText, m, y, w, D(72), TRUE);           y += D(78);
    MoveWindow(mSend, m, y, w, D(44), TRUE);           y += D(52);
    MoveWindow(mL3, m, y, w, lab, TRUE);               y += lab;
    MoveWindow(mList, m, y, w, (h - y - m > D(40)) ? h - y - m : D(40), TRUE);
}

static HWND Mk(const WCHAR *cls, const WCHAR *text, DWORD style, int id)
{
    return CreateWindowExW(wcscmp(cls, L"EDIT") == 0 ? WS_EX_CLIENTEDGE : 0, cls, text, WS_CHILD | WS_VISIBLE | style, 0, 0, 10, 10, mWnd, (HMENU)(INT_PTR)id, GetModuleHandleW(NULL), NULL);
}

static void Fonts(void)
{
    HWND  a[8];
    HFONT old = mFont;
    int   i;

    a[0] = mState; a[1] = mL1; a[2] = mTo; a[3] = mL2; a[4] = mText; a[5] = mSend; a[6] = mL3; a[7] = mList;
    mFont = CreateFontW(-D(15), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Microsoft JhengHei UI");
    for (i = 0; i < 8; i++) {
        SendMessageW(a[i], WM_SETFONT, (WPARAM)mFont, TRUE);
    }
    if (old != NULL) {
        DeleteObject(old);
    }
}

static LRESULT CALLBACK Proc(HWND w, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_CREATE:
        mWnd   = w;
        mState = Mk(L"STATIC", L"", 0, ID_STATE);
        mL1    = Mk(L"STATIC", L"傳給（號碼）", 0, 0);
        mTo    = Mk(L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, ID_TO);
        mL2    = Mk(L"STATIC", L"內容", 0, 0);
        mText  = Mk(L"EDIT", L"", WS_TABSTOP | ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN | WS_VSCROLL, ID_TEXT);
        mSend  = Mk(L"BUTTON", L"傳送一則", WS_TABSTOP | BS_PUSHBUTTON | WS_DISABLED, ID_SEND);
        mL3    = Mk(L"STATIC", L"收到的簡訊（最新的在上面）", 0, 0);
        mList  = Mk(L"EDIT", L"", ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | WS_VSCROLL, ID_LIST);
        SendMessageW(mTo, EM_SETLIMITTEXT, 40, 0);
        SendMessageW(mText, EM_SETLIMITTEXT, 320, 0);
        SendMessageW(mList, EM_SETLIMITTEXT, 0, 0);
        Fonts();
        ShowState();
        LoadInbox();
        SetTimer(w, 1, 1000, NULL);
        return 0;
    case WM_SIZE:
        Layout();
        return 0;
    case WM_DPICHANGED: {
        const RECT *r = (const RECT *)lp;
        SetWindowPos(w, NULL, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
        Fonts();
        Layout();
        return 0;
    }
    case WM_TIMER:
        ShowState();
        LoadInbox();
        return 0;
    case WM_COMMAND:
        if (LOWORD(wp) == ID_SEND && HIWORD(wp) == BN_CLICKED) {
            Send1();
        }
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(w, msg, wp, lp);
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE prev, PWSTR cmd, int show)
{
    WNDCLASSW c;
    MSG       m;
    HWND      w;
    int       sw, sh;

    (void)prev;
    (void)cmd;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    memset(&c, 0, sizeof(c));
    c.lpfnWndProc   = Proc;
    c.hInstance     = inst;
    c.hCursor       = LoadCursorW(NULL, IDC_ARROW);
    c.hbrBackground = GetSysColorBrush(COLOR_BTNFACE);
    c.lpszClassName = L"KlimtSms";
    RegisterClassW(&c);
    sw = MulDiv(440, (int)GetDpiForSystem(), 96);
    sh = MulDiv(640, (int)GetDpiForSystem(), 96);
    sw = min(sw, GetSystemMetrics(SM_CXFULLSCREEN));
    sh = min(sh, GetSystemMetrics(SM_CYFULLSCREEN));
    w = CreateWindowExW(0, L"KlimtSms", L"klimt 簡訊 v0.9", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, CW_USEDEFAULT, 0, sw, sh, NULL, NULL, inst, NULL);
    if (w == NULL) {
        return 1;
    }
    ShowWindow(w, show);
    while (GetMessageW(&m, NULL, 0, 0) > 0) {
        if (!IsDialogMessageW(w, &m)) {
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
    }
    return (int)m.wParam;
}
