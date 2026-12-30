#pragma once
#include <vector>

struct CpuInfo;

namespace temp {

struct Reading {
    float celsius;
    int   core;        // logical core (Intel), CCD index (AMD Zen), -1 if unbound
    char  label[32];   // "Core 0", "CCD 0 (Tctl)", "ACPI TZ00" ...
};

// Source priority:
//   1) Intel: MSR IA32_THERM_STATUS (0x19C) per logical core + TjMax (0x1A2);
//   2) AMD Zen (displayFamily >= 23): Tctl per CCD via SMN 0x59800;
//   3) AMD pre-Zen: northbridge register 0xA4 at 0:18.3;
//   4) fallback: ACPI thermal zones via WMI (one abstract zone).
void Refresh(const CpuInfo& cpu, std::vector<Reading>& out);

} // namespace temp
