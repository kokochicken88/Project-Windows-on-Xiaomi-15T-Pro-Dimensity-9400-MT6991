// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Ko_KO_CHICKEN
/* Linux mock of the Win32 pieces kgdrm.c uses (pIMP host test only) - v0.11: env / module name / thread id;
 * v0.14: events, waitable timers, condition variables; Sleep() lasts until the next 15.6 ms timer tick like on
 * Windows. */
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <pthread.h>
#include <sched.h>
#include <unistd.h>
#include <wchar.h>
#include "sal.h"
#define _IRQL_requires_max_(x)
#define _IRQL_requires_(x)
#define _IRQL_raises_(x)
#define _IRQL_saves_
#define _IRQL_restores_
#define _Function_class_(x)
#define __stdcall
#define WINAPI
#define CALLBACK
#define APIENTRY
#define NTAPI
#define CONST const
#define VOID void
#define FAR
#define NEAR
#define IN
#define OUT
#define OPTIONAL
#define __drv_requiresIRQL(x)
#define DECLSPEC_ALIGN(x) __attribute__((aligned(x)))
#define DECLSPEC_IMPORT
#define EXTERN_C extern
#define FORCEINLINE static inline
#define C_ASSERT(e) _Static_assert(e, #e)
#define TRUE 1
#define FALSE 0
typedef void *PVOID, *LPVOID, *HANDLE, *HMODULE, *HWND, *HDC, *HMONITOR, *HINSTANCE, *PHANDLE;
typedef long long (*FARPROC)(void);
typedef uint8_t BYTE, UCHAR, BOOLEAN, *PBYTE, *PUCHAR, *PBOOLEAN;
typedef int8_t CHAR, *PCHAR;
typedef uint16_t WORD, USHORT, WCHAR, *PWCHAR, *PWSTR, *LPWSTR;
typedef const uint16_t *PCWSTR, *LPCWSTR;
typedef int16_t SHORT;
typedef int32_t BOOL, INT, LONG, *PLONG, NTSTATUS, *PINT, HRESULT;
typedef uint32_t UINT, ULONG, DWORD, *PUINT, *PULONG, *LPDWORD, UINT32, *PUINT32, ULONG32;
typedef int32_t INT32;
typedef int64_t LONGLONG, INT64, LONG64;
typedef uint64_t ULONGLONG, UINT64, ULONG64, *PUINT64, *PULONG64, DWORD64, ULONG_PTR, SIZE_T, UINT_PTR, DWORD_PTR;
typedef int64_t LONG_PTR, INT_PTR;
typedef float FLOAT;
typedef char *LPSTR; typedef const char *LPCSTR, *PCSTR;
typedef uint32_t ACCESS_MASK;
typedef union { struct { uint32_t LowPart; int32_t HighPart; }; struct { uint32_t LowPart; int32_t HighPart; } u; int64_t QuadPart; } LARGE_INTEGER, *PLARGE_INTEGER;
typedef union { struct { uint32_t LowPart; uint32_t HighPart; }; uint64_t QuadPart; } ULARGE_INTEGER;
typedef struct { uint32_t LowPart; int32_t HighPart; } LUID, *PLUID;
typedef struct { uint32_t Data1; uint16_t Data2, Data3; uint8_t Data4[8]; } GUID;
typedef struct { int32_t left, top, right, bottom; } RECT, RECTL, *PRECT;
typedef struct { int32_t x, y; } POINT, POINTL;
typedef struct { int32_t cx, cy; } SIZE;
typedef struct { BYTE peRed, peGreen, peBlue, peFlags; } PALETTEENTRY;
typedef enum { PowerDeviceUnspecified = 0, PowerDeviceD0, PowerDeviceD1, PowerDeviceD2, PowerDeviceD3 } DEVICE_POWER_STATE;
typedef struct _OBJECT_ATTRIBUTES *POBJECT_ATTRIBUTES;
typedef struct _SECURITY_ATTRIBUTES { int dummy; } SECURITY_ATTRIBUTES, *LPSECURITY_ATTRIBUTES;
typedef struct _RGNDATA { int dummy; } RGNDATA;
#define STATUS_SUCCESS ((NTSTATUS)0)
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000DL)
#define STATUS_TIMEOUT ((NTSTATUS)0x00000102L)
#define NT_SUCCESS(s) ((NTSTATUS)(s) >= 0)
#define MAX_PATH 260
#define INFINITE 0xFFFFFFFFu
/* sync */
typedef pthread_mutex_t CRITICAL_SECTION, *LPCRITICAL_SECTION;
void InitializeCriticalSection(CRITICAL_SECTION *);
#define EnterCriticalSection(c) pthread_mutex_lock(c)
#define LeaveCriticalSection(c) pthread_mutex_unlock(c)
#define DeleteCriticalSection(c) pthread_mutex_destroy(c)
typedef struct { int done; pthread_mutex_t m; } INIT_ONCE, *PINIT_ONCE;
#define INIT_ONCE_STATIC_INIT { 0, PTHREAD_MUTEX_INITIALIZER }
typedef BOOL (*PINIT_ONCE_FN)(PINIT_ONCE, PVOID, PVOID *);
BOOL InitOnceExecuteOnce(PINIT_ONCE, PINIT_ONCE_FN, PVOID, LPVOID *);
#define InterlockedIncrement(p) __sync_add_and_fetch((p), 1)
#define InterlockedDecrement(p) __sync_sub_and_fetch((p), 1)
#define InterlockedExchange(p, v) __sync_lock_test_and_set((p), (v))
#define MemoryBarrier() __sync_synchronize()
#define SwitchToThread() sched_yield()
#define YieldProcessor() __builtin_ia32_pause()
void Sleep(DWORD ms);
#define InterlockedCompareExchange(p, v, c) __sync_val_compare_and_swap((p), (c), (v))
#define InterlockedCompareExchange64(p, v, c) __sync_val_compare_and_swap((p), (c), (v))
#define InterlockedIncrement64(p) __sync_add_and_fetch((p), 1)
#define InterlockedExchangeAdd(p, v) __sync_fetch_and_add((p), (v))
#define InterlockedExchangeAdd64(p, v) __sync_fetch_and_add((p), (v))
#define InterlockedExchange64(p, v) __sync_lock_test_and_set((p), (v))
typedef pthread_mutex_t SRWLOCK;
#define SRWLOCK_INIT PTHREAD_MUTEX_INITIALIZER
#define AcquireSRWLockExclusive(l) pthread_mutex_lock(l)
#define ReleaseSRWLockExclusive(l) pthread_mutex_unlock(l)
typedef pthread_cond_t CONDITION_VARIABLE;
void InitializeConditionVariable(CONDITION_VARIABLE *);
#define WakeAllConditionVariable(c) pthread_cond_broadcast(c)
#define WakeConditionVariable(c) pthread_cond_signal(c)
BOOL SleepConditionVariableCS(CONDITION_VARIABLE *, CRITICAL_SECTION *, DWORD);
#define WAIT_OBJECT_0 0
#define WAIT_TIMEOUT 0x102
#define TIMER_ALL_ACCESS 0x1F0003
HANDLE CreateEventW(LPSECURITY_ATTRIBUTES, BOOL, BOOL, LPCWSTR);
BOOL SetEvent(HANDLE);
DWORD WaitForSingleObject(HANDLE, DWORD);
HANDLE CreateWaitableTimerExW(LPSECURITY_ATTRIBUTES, LPCWSTR, DWORD, DWORD);
BOOL SetWaitableTimer(HANDLE, const LARGE_INTEGER *, LONG, void *, LPVOID, BOOL);
typedef DWORD (*LPTHREAD_START_ROUTINE)(LPVOID);
HANDLE CreateThread(LPSECURITY_ATTRIBUTES, SIZE_T, LPTHREAD_START_ROUTINE, LPVOID, DWORD, LPDWORD);
BOOL CloseHandle(HANDLE);
BOOL QueryPerformanceCounter(LARGE_INTEGER *);
BOOL QueryPerformanceFrequency(LARGE_INTEGER *);
HMODULE LoadLibraryW(LPCWSTR);
FARPROC GetProcAddress(HMODULE, LPCSTR);
DWORD GetCurrentProcessId(void);
DWORD GetCurrentThreadId(void);
DWORD GetEnvironmentVariableA(LPCSTR, LPSTR, DWORD);
/* v0.16: one file whose text is mock_file (NULL = it does not exist) */
#define GENERIC_READ 0x80000000u
#define FILE_SHARE_READ 1
#define OPEN_EXISTING 3
#ifndef FILE_ATTRIBUTE_NORMAL
#define FILE_ATTRIBUTE_NORMAL 0x80
#endif
#ifndef INVALID_HANDLE_VALUE
#define INVALID_HANDLE_VALUE ((HANDLE)(intptr_t)-1)
#endif
HANDLE CreateFileA(LPCSTR, DWORD, DWORD, void *, DWORD, DWORD, HANDLE);
BOOL ReadFile(HANDLE, void *, DWORD, DWORD *, void *);
DWORD GetModuleFileNameA(HMODULE, LPSTR, DWORD);
typedef uint16_t UINT16; typedef int16_t INT16; typedef uint8_t UINT8; typedef int8_t INT8;
#define DECLARE_HANDLE(n) typedef struct n##__ { int unused; } *n
#define DEFINE_GUID(n, ...) extern const GUID n
#ifndef _IRQL_requires_max_
#define _IRQL_requires_max_(x)
#endif
#ifndef _IRQL_requires_
#define _IRQL_requires_(x)
#endif
