// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 Ko_KO_CHICKEN
/*
 * klimtmodem_inst_v0_9.c - Root-enumerated PnP device installer/remover
 * using documented Windows SetupAPI + NewDev APIs (no devcon.exe redistribution).
 *
 * Usage (Run as administrator):
 *   klimtmodem_inst.exe install <full_inf_path> <hwid>
 *   klimtmodem_inst.exe remove  <hwid>
 *   klimtmodem_inst.exe find    <hwid>
 */
#define UNICODE
#define _UNICODE
#include <windows.h>
#include <setupapi.h>
#include <newdev.h>
#include <stdio.h>
#include <wchar.h>

#pragma comment(lib, "setupapi.lib")
#pragma comment(lib, "newdev.lib")

static BOOL MultiSzContainsI(const WCHAR *msz, const WCHAR *needle)
{
    const WCHAR *p = msz;
    while (*p != L'\0') {
        if (_wcsicmp(p, needle) == 0) {
            return TRUE;
        }
        p += wcslen(p) + 1;
    }
    return FALSE;
}

static DWORD FindMatchingRootDevices(const WCHAR *hwId, BOOL doRemove)
{
    HDEVINFO set;
    SP_DEVINFO_DATA dev;
    DWORD idx = 0, found = 0;

    set = SetupDiGetClassDevsW(NULL, L"ROOT", NULL, DIGCF_ALLCLASSES);
    if (set == INVALID_HANDLE_VALUE) {
        wprintf(L"SetupDiGetClassDevsW failed: %lu\n", GetLastError());
        return 0;
    }

    dev.cbSize = sizeof(dev);
    while (SetupDiEnumDeviceInfo(set, idx++, &dev)) {
        WCHAR buf[1024];
        DWORD regType = 0, req = 0;
        RtlZeroMemory(buf, sizeof(buf));
        if (!SetupDiGetDeviceRegistryPropertyW(set, &dev, SPDRP_HARDWAREID,
                                               &regType, (PBYTE)buf, sizeof(buf) - 4, &req)) {
            continue;
        }
        if (MultiSzContainsI(buf, hwId)) {
            WCHAR instId[512];
            found++;
            if (SetupDiGetDeviceInstanceIdW(set, &dev, instId, ARRAYSIZE(instId), NULL)) {
                wprintf(L"  [%lu] %ls\n", found, instId);
            }
            if (doRemove) {
                if (SetupDiCallClassInstaller(DIF_REMOVE, set, &dev)) {
                    wprintf(L"      -> removed OK\n");
                } else {
                    wprintf(L"      -> DIF_REMOVE failed: %lu\n", GetLastError());
                }
            }
        }
    }

    SetupDiDestroyDeviceInfoList(set);
    return found;
}

static int DoInstall(const WCHAR *infPath, const WCHAR *hwId)
{
    GUID classGuid;
    WCHAR className[64];
    WCHAR fullInf[MAX_PATH];
    BOOL reboot = FALSE;
    DWORD existing;

    if (GetFullPathNameW(infPath, ARRAYSIZE(fullInf), fullInf, NULL) == 0) {
        wprintf(L"ERROR: invalid INF path: %ls\n", infPath);
        return 1;
    }
    if (GetFileAttributesW(fullInf) == INVALID_FILE_ATTRIBUTES) {
        wprintf(L"ERROR: INF not found: %ls\n", fullInf);
        return 1;
    }

    wprintf(L"== Pre-staging driver package into DriverStore...\n");
    if (!DiInstallDriverW(NULL, fullInf, 0, &reboot)) {
        DWORD err = GetLastError();
        wprintf(L"   DiInstallDriverW returned err=%lu (0x%08lX), continuing with SetupAPI...\n", err, err);
    }

    existing = FindMatchingRootDevices(hwId, FALSE);
    if (existing == 0) {
        HDEVINFO set;
        SP_DEVINFO_DATA dev;
        WCHAR mszHwId[256];
        size_t len = wcslen(hwId);

        if (len == 0 || len + 2 >= ARRAYSIZE(mszHwId)) {
            wprintf(L"ERROR: invalid HWID length\n");
            return 2;
        }
        RtlZeroMemory(&classGuid, sizeof(classGuid));
        RtlZeroMemory(className, sizeof(className));
        if (!SetupDiGetINFClassW(fullInf, &classGuid, className, ARRAYSIZE(className), NULL)) {
            wprintf(L"ERROR: SetupDiGetINFClassW failed: %lu\n", GetLastError());
            return 3;
        }

        wprintf(L"== Creating root-enumerated device %ls (class %ls)...\n", hwId, className);
        set = SetupDiCreateDeviceInfoList(&classGuid, NULL);
        if (set == INVALID_HANDLE_VALUE) {
            wprintf(L"ERROR: SetupDiCreateDeviceInfoList failed: %lu\n", GetLastError());
            return 4;
        }
        RtlZeroMemory(&dev, sizeof(dev));
        dev.cbSize = sizeof(dev);
        if (!SetupDiCreateDeviceInfoW(set, className, &classGuid, NULL, NULL, DICD_GENERATE_ID, &dev)) {
            wprintf(L"ERROR: SetupDiCreateDeviceInfoW failed: %lu\n", GetLastError());
            SetupDiDestroyDeviceInfoList(set);
            return 5;
        }

        RtlZeroMemory(mszHwId, sizeof(mszHwId));
        wcscpy_s(mszHwId, ARRAYSIZE(mszHwId), hwId);
        if (!SetupDiSetDeviceRegistryPropertyW(set, &dev, SPDRP_HARDWAREID,
                                               (const BYTE *)mszHwId,
                                               (DWORD)((len + 2) * sizeof(WCHAR)))) {
            wprintf(L"ERROR: SetupDiSetDeviceRegistryPropertyW failed: %lu\n", GetLastError());
            SetupDiDestroyDeviceInfoList(set);
            return 6;
        }
        if (!SetupDiCallClassInstaller(DIF_REGISTERDEVICE, set, &dev)) {
            wprintf(L"ERROR: DIF_REGISTERDEVICE failed: %lu\n", GetLastError());
            SetupDiDestroyDeviceInfoList(set);
            return 7;
        }
        SetupDiDestroyDeviceInfoList(set);
    } else {
        wprintf(L"== Existing %ls device(s) found (%lu) - updating driver...\n", hwId, existing);
    }

    wprintf(L"== Binding driver %ls to %ls...\n", fullInf, hwId);
    if (!UpdateDriverForPlugAndPlayDevicesW(NULL, hwId, fullInf, INSTALLFLAG_FORCE, &reboot)) {
        DWORD err = GetLastError();
        wprintf(L"ERROR: UpdateDriverForPlugAndPlayDevicesW failed: %lu (0x%08lX)\n", err, err);
        return 8;
    }

    wprintf(L"== Installed OK (reboot_required=%ls)\n", reboot ? L"YES" : L"NO");
    return 0;
}

/* Windows keeps "metered connection" per adapter here; the Settings app writes the same value. */
static int DoMetered(const WCHAR *hwId)
{
    HDEVINFO set = SetupDiGetClassDevsW(NULL, L"ROOT", NULL, DIGCF_ALLCLASSES);
    SP_DEVINFO_DATA dev;
    DWORD idx = 0;
    int rc = 1;

    if (set == INVALID_HANDLE_VALUE) {
        return 1;
    }

    dev.cbSize = sizeof(dev);
    while (SetupDiEnumDeviceInfo(set, idx++, &dev)) {
        WCHAR buf[1024];
        WCHAR id[64];
        WCHAR path[200];
        DWORD type = 0, len = sizeof(id) - sizeof(WCHAR), two = 2;
        HKEY k, p;

        RtlZeroMemory(buf, sizeof(buf));
        RtlZeroMemory(id, sizeof(id));
        if (!SetupDiGetDeviceRegistryPropertyW(set, &dev, SPDRP_HARDWAREID, NULL, (PBYTE)buf, sizeof(buf) - 4, NULL) || !MultiSzContainsI(buf, hwId)) {
            continue;
        }

        k = SetupDiOpenDevRegKey(set, &dev, DICS_FLAG_GLOBAL, 0, DIREG_DRV, KEY_READ);
        if (k == INVALID_HANDLE_VALUE) {
            continue;
        }

        if (RegQueryValueExW(k, L"NetCfgInstanceId", NULL, &type, (PBYTE)id, &len) == ERROR_SUCCESS && type == REG_SZ && id[0] == L'{') {
            swprintf_s(path, ARRAYSIZE(path), L"SOFTWARE\\Microsoft\\DusmSvc\\Profiles\\%ls\\*", id);
            if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, path, 0, NULL, 0, KEY_SET_VALUE, NULL, &p, NULL) == ERROR_SUCCESS) {
                if (RegSetValueExW(p, L"UserCost", 0, REG_DWORD, (const BYTE *)&two, sizeof(two)) == ERROR_SUCCESS) {
                    wprintf(L"== 4G adapter marked as a metered connection\n");
                    rc = 0;
                }
                RegCloseKey(p);
            }
        }

        RegCloseKey(k);
    }

    SetupDiDestroyDeviceInfoList(set);
    return rc;
}

int wmain(int argc, wchar_t *argv[])
{
    if (argc >= 3 && _wcsicmp(argv[1], L"metered") == 0) {
        return DoMetered(argv[2]);
    }
    if (argc >= 4 && _wcsicmp(argv[1], L"install") == 0) {
        return DoInstall(argv[2], argv[3]);
    }
    if (argc >= 3 && _wcsicmp(argv[1], L"remove") == 0) {
        DWORD n = FindMatchingRootDevices(argv[2], TRUE);
        wprintf(L"Removed %lu matching device(s).\n", n);
        return 0;
    }
    if (argc >= 3 && _wcsicmp(argv[1], L"find") == 0) {
        DWORD n = FindMatchingRootDevices(argv[2], FALSE);
        wprintf(L"Found %lu matching device(s).\n", n);
        return (n > 0) ? 0 : 1;
    }
    wprintf(L"Usage:\n");
    wprintf(L"  klimtmodem_inst.exe install <inf_path> <hwid>\n");
    wprintf(L"  klimtmodem_inst.exe remove  <hwid>\n");
    wprintf(L"  klimtmodem_inst.exe find    <hwid>\n");
    return 2;
}
