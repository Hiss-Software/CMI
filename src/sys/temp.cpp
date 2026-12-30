#include "temp.h"
#include "cpu_info.h"
#include "kernel/cmi_kernel.h"

#include <windows.h>
#include <wbemidl.h>
#include <cstdio>

namespace temp {

// ---------------- Intel: MSR per logical core ----------------
static bool IntelPerCore(const CpuInfo& cpu, std::vector<Reading>& out) {
    if (!gKernel.ok) return false;

    // TjMax lives in MSR 0x1A2 bits 23:16 (same on every core).
    unsigned long long tj = gKernel.Msr(0, 0x1A2);
    int tjmax = (int)((tj >> 16) & 0xFF);
    if (tjmax <= 0 || tjmax > 200) return false;

    bool got = false;
    for (unsigned lc = 0; lc < cpu.logicalCores; ++lc) {
        unsigned long long v = gKernel.Msr(lc, 0x19C);
        if (!v) continue;
        float t = (float)tjmax - (float)((v >> 16) & 0x7F);
        if (t < -10.0f || t > 140.0f) continue;
        bool dup = false;                    // HT siblings report the same value
        for (const Reading& r : out)
            if (r.celsius == t && r.core >= 0) { dup = true; break; }
        if (dup) continue;
        Reading rd{ t, (int)lc, "" };
        std::snprintf(rd.label, sizeof rd.label, "Core %u", lc);
        out.push_back(rd);
        got = true;
    }
    return got;
}

// ---------------- AMD Zen (F17h/F19h): Tctl per CCD via SMN ----------------
// SMN access goes through the Data Fabric: write the SMN address to
// 0:18.0 offset 0x60, read the value from 0:18.0 offset 0x64.
// THM_TCON_CUR_TMP = 0x59800; multi-CCD chips expose one instance per CCD
// at 0x59800 + 0x100000 * ccd. Bits 30:21 = temperature, 0.125 C steps,
// virtual offset -49 C.
static bool SmnRead(unsigned addr, unsigned& val) {
    if (!gKernel.ok) return false;
    gKernel.PciWriteDword(0, 0x18, 0, 0x60, addr);
    val = gKernel.PciDword(0, 0x18, 0, 0x64);
    return true;
}

static float SmnTemp(unsigned v) {
    return (float)((v >> 21) & 0x7FF) * 0.125f - 49.0f;
}

static bool AmdZen(const CpuInfo& cpu, std::vector<Reading>& out) {
    if (cpu.displayFamily < 23) return false;    // Zen: family 17h/19h and newer
    bool   got = false;
    float  seen[8];
    int    n = 0;
    for (unsigned ccd = 0; ccd < 8; ++ccd) {
        unsigned v;
        if (!SmnRead(0x59800u + 0x100000u * ccd, v)) break;
        float t = SmnTemp(v);
        if (t < -40.0f || t > 125.0f) break;
        bool dup = false;
        for (int i = 0; i < n; ++i) if (seen[i] == t) dup = true;
        if (!dup) {
            seen[n++] = t;
            Reading rd{ t, (int)ccd, "" };
            std::snprintf(rd.label, sizeof rd.label, "CCD %u (Tctl)", ccd);
            out.push_back(rd);
            got = true;
        }
    }
    if (!got) {                                  // at least report Tctl of CCD0
        unsigned v;
        if (SmnRead(0x59800u, v)) {
            Reading rd{ SmnTemp(v), -1, "" };
            std::snprintf(rd.label, sizeof rd.label, "Tctl");
            out.push_back(rd);
            got = true;
        }
    }
    return got;
}

// ---------------- AMD pre-Zen (K8..K15): 0:18.3 / 0xA4 ----------------
// Bits 31:21 of the northbridge temperature register, 0.125 C steps,
// already in Celsius (no -49 offset on pre-Zen).
static bool AmdPreZen(std::vector<Reading>& out) {
    if (!gKernel.ok) return false;
    unsigned v = gKernel.PciDword(0, 0x18, 3, 0xA4);
    if (!v) return false;
    float t = (float)((v >> 21) & 0x7FF) * 0.125f;
    if (t < -40.0f || t > 125.0f) return false;
    Reading rd{ t, -1, "" };
    std::snprintf(rd.label, sizeof rd.label, "CPU (NB 0xA4)");
    out.push_back(rd);
    return true;
}

// ---------------- Fallback: ACPI thermal zones via WMI ----------------
static bool WmiAcpiZones(std::vector<Reading>& out) {
    HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    bool uninit = SUCCEEDED(hr) && hr != RPC_E_CHANGED_MODE;
    bool ok = false;
    IWbemLocator* loc = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_WbemLocator, nullptr, CLSCTX_INPROC_SERVER,
                                   IID_IWbemLocator, (void**)&loc))) {
        IWbemServices* svc = nullptr;
        BSTR ns = SysAllocString(L"root\\cimv2");
        if (SUCCEEDED(loc->ConnectServer(ns, nullptr, nullptr, nullptr,
                                         0, nullptr, nullptr, &svc))) {
            IEnumWbemClassObject* en = nullptr;
            BSTR q = SysAllocString(L"SELECT CurrentTemperature,InstanceName"
                                    L" FROM MSAcpi_ThermalZoneTemperature");
            if (SUCCEEDED(svc->ExecQuery(BSTR(L"WQL"), q,
                                         WBEM_FLAG_FORWARD_ONLY, nullptr, &en))) {
                IWbemClassObject* obj = nullptr;
                ULONG n = 0;
                int zone = 0;
                while (en->Next(0, 1, &obj, &n) == S_OK && n) {
                    VARIANT vt; VariantInit(&vt);
                    if (SUCCEEDED(obj->Get(L"CurrentTemperature", 0, &vt, nullptr, nullptr))
                        && vt.vt == VT_I4) {
                        float t = (float)vt.lVal / 10.0f - 273.15f; // tenths of Kelvin
                        VARIANT inst; VariantInit(&inst);
                        char label[32];
                        if (SUCCEEDED(obj->Get(L"InstanceName", 0, &inst, nullptr, nullptr))
                            && inst.vt == VT_BSTR)
                            std::snprintf(label, sizeof label, "ACPI %ls", inst.bstrVal);
                        else
                            std::snprintf(label, sizeof label, "ACPI zone %d", zone);
                        VariantClear(&inst);
                        Reading rd{ t, -1, "" };
                        std::snprintf(rd.label, sizeof rd.label, "%s", label);
                        out.push_back(rd);
                        ok = true;
                    }
                    VariantClear(&vt);
                    obj->Release();
                    ++zone;
                }
                en->Release();
            }
            SysFreeString(q);
        }
        SysFreeString(ns);
    }
    if (loc) loc->Release();
    if (uninit) CoUninitialize();
    return ok;
}

void Refresh(const CpuInfo& cpu, std::vector<Reading>& out) {
    out.clear();
    bool isAmd   = cpu.vendor.find("AMD") != std::string::npos
                || cpu.vendor.find("AuthenticAMD") != std::string::npos;
    bool isIntel = cpu.vendor.find("Intel") != std::string::npos
                || cpu.vendor.find("GenuineIntel") != std::string::npos;

    if (isAmd) {
        if (AmdZen(cpu, out)) return;
        if (AmdPreZen(out))   return;
    } else if (isIntel) {
        if (IntelPerCore(cpu, out)) return;
    }
    WmiAcpiZones(out);
}

} // namespace temp
