#define _WIN32_WINNT 0x0601
#include "temp.h"
#include "kernel/cmi_kernel.h"

#include <windows.h>
#include <objbase.h>
#include <wbemidl.h>
#include <intrin.h>
#include <cstring>

#include <cstdio>
#include <string>
#include <vector>

// ---------- State ----------

static IWbemServices* g_wmiSvc = nullptr;
static bool g_isIntel = false;
static bool g_isAmd   = false;
static unsigned g_cores = 0;

// ---------- Detect CPU vendor and core count ----------

static void DetectCpu() {
    int regs[4] = {};
    __cpuid(regs, 0);
    char vend[13] = {};
    std::memcpy(vend + 0, &regs[1], 4);
    std::memcpy(vend + 4, &regs[3], 4);
    std::memcpy(vend + 8, &regs[2], 4);
    g_isIntel = std::string_view(vend) == "GenuineIntel";
    g_isAmd   = std::string_view(vend) == "AuthenticAMD";

    // Logical core count from the active processor mask.
    unsigned n = GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
    g_cores = n > 0 && n <= 1024 ? n : 0;
}

// ---------- WMI: ACPI thermal zones ----------

static std::string WtoUtf8(const wchar_t* w) {
    if (!w) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string s((size_t)n - 1, 0);
    WideCharToMultiByte(CP_UTF8, 0, w, -1, s.data(), n, nullptr, nullptr);
    return s;
}

static bool WmiInit() {
    if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)))
        return false;

    HRESULT hr = CoInitializeSecurity(nullptr, -1, nullptr, nullptr,
        RPC_C_AUTHN_LEVEL_DEFAULT, RPC_C_IMP_LEVEL_IMPERSONATE,
        nullptr, EOAC_NONE, nullptr);
    if (FAILED(hr) && hr != RPC_E_TOO_LATE)
        return false;

    IWbemLocator* loc = nullptr;
    hr = CoCreateInstance(CLSID_WbemLocator, nullptr, CLSCTX_INPROC_SERVER,
                          IID_IWbemLocator, (void**)&loc);
    if (FAILED(hr)) return false;

    BSTR ns = SysAllocString(L"ROOT\\WMI");
    hr = loc->ConnectServer(ns, nullptr, nullptr, nullptr,
                            WBEM_FLAG_CONNECT_USE_MAX_WAIT,
                            nullptr, nullptr, &g_wmiSvc);
    SysFreeString(ns);
    loc->Release();
    return SUCCEEDED(hr) && g_wmiSvc != nullptr;
}

static std::vector<ThermalZone> WmiRead() {
    std::vector<ThermalZone> out;
    if (!g_wmiSvc) return out;

    BSTR wql = SysAllocString(L"WQL");
    BSTR q = SysAllocString(
        L"SELECT InstanceName, CurrentTemperature FROM MSAcpi_ThermalZoneTemperature");
    IEnumWbemClassObject* en = nullptr;
    HRESULT hr = g_wmiSvc->ExecQuery(wql, q,
        WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY, nullptr, &en);
    SysFreeString(wql); SysFreeString(q);
    if (FAILED(hr)) return out;

    for (;;) {
        IWbemClassObject* obj = nullptr;
        ULONG got = 0;
        if (en->Next(WBEM_INFINITE, 1, &obj, &got) != S_OK || got == 0) break;

        ThermalZone z;
        VARIANT vn, vt;
        VariantInit(&vn); VariantInit(&vt);

        if (SUCCEEDED(obj->Get(L"InstanceName", 0, &vn, nullptr, nullptr))
            && vn.vt == VT_BSTR)
            z.name = WtoUtf8(vn.bstrVal);

        double tenthsK = -1;
        if (SUCCEEDED(obj->Get(L"CurrentTemperature", 0, &vt, nullptr, nullptr))) {
            if (vt.vt == VT_I4)  tenthsK = vt.lVal;
            if (vt.vt == VT_UI4) tenthsK = (double)vt.ulVal;
            if (vt.vt == VT_R4)  tenthsK = vt.fltVal;
            if (vt.vt == VT_R8)  tenthsK = vt.dblVal;
        }
        VariantClear(&vn);
        VariantClear(&vt);
        obj->Release();

        double t = tenthsK / 10.0 - 273.15;
        if (t > -50.0 && t < 150.0) {
            if (z.name.empty()) z.name = "Thermal zone";
            z.celsius = t;
            out.push_back(z);
        }
    }
    en->Release();
    return out;
}

// ---------- MSR: per-core temperature (Intel) ----------

static std::vector<ThermalZone> MsrReadIntel() {
    std::vector<ThermalZone> out;
    if (!gKernel.ok || !g_isIntel || g_cores == 0) return out;

    // TjMax: MSR 0x1A2 bits 23:16, default to 100.
    unsigned tjMax = 100;
    unsigned long long ia2 = gKernel.Msr(0, 0x1A2);
    if (ia2) {
        unsigned t = (unsigned)((ia2 >> 16) & 0xFF);
        if (t >= 70 && t <= 130) tjMax = t;
    }

    for (unsigned c = 0; c < g_cores; ++c) {
        unsigned long long st = gKernel.Msr(c, 0x19C); // IA32_THERM_STATUS
        if (!st) continue;
        unsigned reading = (unsigned)((st >> 16) & 0x7F);
        double t = (double)tjMax - reading;
        if (t < -50.0 || t > 150.0) continue;

        char name[32];
        std::snprintf(name, sizeof name, "CPU core #%u", c);
        out.push_back({ name, t });
    }
    return out;
}

// ---------- Public API ----------

bool TempInit() {
    DetectCpu();
    return WmiInit();
}

std::vector<ThermalZone> TempRead() {
    std::vector<ThermalZone> out;

    // Prefer MSR readings on Intel when the kernel driver is available.
    out = MsrReadIntel();

    // Fall back / supplement with ACPI thermal zones via WMI.
    auto zones = WmiRead();
    for (auto& z : zones) out.push_back(std::move(z));

    return out;
}
