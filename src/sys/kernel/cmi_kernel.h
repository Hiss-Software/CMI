#pragma once
#include <windows.h>
#include <string>
#include <vector>

#include "sys/resource.h"

// Thin wrapper around WinRing0 (WinRing0x64.dll + WinRing0x64.sys,
// packed inside resources.dll and extracted to %TEMP%\cmi_res).
// Provides MSR / PCI config / port I/O access (for SMBus).
struct KernelAccess {
    HMODULE dll = nullptr;
    bool ok = false;
    std::string lastError;

    typedef DWORD (WINAPI* FnInitializeOls)();
    typedef DWORD (WINAPI* FnGetDllStatus)();
    typedef VOID  (WINAPI* FnDeinitializeOls)();
    typedef BOOL  (WINAPI* FnReadMsr)(DWORD, unsigned long long*);
    typedef BYTE  (WINAPI* FnReadIoPortByte)(unsigned short);
    typedef WORD  (WINAPI* FnReadIoPortWord)(unsigned short);
    typedef DWORD (WINAPI* FnReadIoPortDword)(unsigned short);
    typedef VOID  (WINAPI* FnWriteIoPortByte)(unsigned short, BYTE);
    typedef VOID  (WINAPI* FnSetPciAddress)(BYTE, BYTE, BYTE);
    typedef DWORD (WINAPI* FnReadPciConfigDword)(BYTE, BYTE);
    typedef BOOL  (WINAPI* FnReadPciConfigByte)(BYTE, BYTE, BYTE*);

    FnInitializeOls     InitializeOls      = nullptr;
    FnDeinitializeOls   DeinitializeOls    = nullptr;
    FnGetDllStatus      GetDllStatus       = nullptr;
    FnReadMsr           ReadMsr            = nullptr;
    FnReadIoPortByte    ReadIoPortByte     = nullptr;
    FnReadIoPortWord    ReadIoPortWord     = nullptr;
    FnReadIoPortDword   ReadIoPortDword    = nullptr;
    FnWriteIoPortByte   WriteIoPortByte    = nullptr;
    FnSetPciAddress     SetPciAddress      = nullptr;
    FnReadPciConfigDword ReadPciConfigDword = nullptr;

    // SMBus helpers using port I/O (common Intel PCH layout).
    bool SmBusWordRead(unsigned short io, unsigned char dev7,
                       unsigned char cmd, unsigned short& val);
    bool SmBusByteWrite(unsigned short io, unsigned char dev7,
                        unsigned char cmd, unsigned char val);

    bool Init() {
        if (ok) return true;

        // Preferred: extract WinRing0 from resources.dll and load by full path.
        std::wstring dllPath;
        if (res::LoadModule()) {
            std::wstring dir = res::EnsureWinRing0(); // extracts dll + sys
            if (!dir.empty())
                dllPath = res::WinRing0DllPath();
        }
        // Fallback (dev builds without resources.dll): next to the exe / PATH.
        dll = !dllPath.empty()
            ? LoadLibraryW(dllPath.c_str())
            : LoadLibraryW(L"WinRing0x64.dll");
        if (!dll) {
            lastError = "WinRing0x64.dll not found "
                        "(resources.dll missing or extraction failed)";
            return false;
        }

        auto load = [&](const char* name, void** dst) {
            *dst = (void*)GetProcAddress(dll, name);
        };
        load("InitializeOls",      (void**)&InitializeOls);
        load("DeinitializeOls",    (void**)&DeinitializeOls);
        load("GetDllStatus",       (void**)&GetDllStatus);
        load("ReadMsr",            (void**)&ReadMsr);
        load("ReadIoPortByte",     (void**)&ReadIoPortByte);
        load("ReadIoPortWord",     (void**)&ReadIoPortWord);
        load("ReadIoPortDword",    (void**)&ReadIoPortDword);
        load("WriteIoPortByte",    (void**)&WriteIoPortByte);
        load("SetPciAddress",      (void**)&SetPciAddress);
        load("ReadPciConfigDword", (void**)&ReadPciConfigDword);

        if (!InitializeOls || !DeinitializeOls || !GetDllStatus || !ReadMsr
            || !ReadIoPortByte || !ReadIoPortWord || !ReadIoPortDword
            || !WriteIoPortByte || !SetPciAddress || !ReadPciConfigDword) {
            lastError = "missing exports (check dll version)";
            return false;
        }

        DWORD st = InitializeOls();
        if (st != 0) {
            // 2 = driver not loaded, 5 = install failed (often missing admin rights).
            lastError = "InitializeOls failed, status " + std::to_string(st)
                      + (st == 2 ? " (run cmi.exe as Administrator)" : "");
            return false;
        }
        ok = true;
        return true;
    }

    ~KernelAccess() {
        if (ok && DeinitializeOls) DeinitializeOls();
        if (dll) FreeLibrary(dll);
    }

    unsigned long long Msr(unsigned proc, unsigned index) {
        if (!ok) return 0;
        // WinRing0 reads MSR on the current thread; pin to the requested logical CPU.
        HANDLE th = GetCurrentThread();
        GROUP_AFFINITY ga{}, prev{};
        ga.Group = proc >= 64 ? (WORD)(proc / 64) : 0;
        ga.Mask = (KAFFINITY)1 << (proc & 63);
        if (SetThreadGroupAffinity(th, &ga, &prev)) {
            unsigned long long v = 0;
            ReadMsr(index, &v);
            SetThreadGroupAffinity(th, &prev, nullptr);
            return v;
        }
        unsigned long long v = 0;
        ReadMsr(index, &v);
        return v;
    }

    unsigned long PciDword(unsigned bus, unsigned dev, unsigned fn, unsigned off) {
        if (!ok) return 0;
        SetPciAddress((BYTE)((bus << 8) | (dev << 3) | fn), 0, 0);
        return ReadPciConfigDword(0, (BYTE)(off & 0xFC));
    }
};

extern KernelAccess gKernel;
