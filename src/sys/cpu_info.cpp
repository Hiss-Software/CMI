#define _WIN32_WINNT 0x0601
#include "cpu_info.h"

#include "live.h"
#include "temp.h"
#include "spd.h"
#include "kernel/cmi_kernel.h"

#include <windows.h>
#include <powrprof.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cstdlib>

// ---------- External assembly helpers (see src/asm/cpu_asm.S) ----------

struct CpuId { unsigned eax, ebx, ecx, edx; };

#if defined(__x86_64__) || defined(_M_X64)

extern "C" {
void cmi_cpuid(unsigned leaf, unsigned sub, unsigned* out);
unsigned long long cmi_rdtsc();
}

static CpuId Cpuid(unsigned leaf, unsigned sub = 0) {
    std::array<unsigned, 4> r{};
    cmi_cpuid(leaf, sub, r.data());
    return { r[0], r[1], r[2], r[3] };
}

#else // Non-x86-64 fallback.

#include <intrin.h>

static CpuId Cpuid(unsigned leaf, unsigned sub = 0) {
    std::array<int, 4> r{};
    __cpuidex(r.data(), (int)leaf, (int)sub);
    return { (unsigned)r[0], (unsigned)r[1], (unsigned)r[2], (unsigned)r[3] };
}

#endif

// ---------- CPUID ----------

static std::string Trim(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return {};
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

static std::string ReadBrand() {
    unsigned maxExt = Cpuid(0x80000000).eax;
    if (maxExt < 0x80000004) return {};
    CpuId r0 = Cpuid(0x80000002);
    CpuId r1 = Cpuid(0x80000003);
    CpuId r2 = Cpuid(0x80000004);
    std::string s;
    s.append(reinterpret_cast<const char*>(&r0.eax), 16);
    s.append(reinterpret_cast<const char*>(&r1.eax), 16);
    s.append(reinterpret_cast<const char*>(&r2.eax), 16);
    return Trim(s);
}

static std::string ReadVendor() {
    CpuId r = Cpuid(0);
    char v[13]{};
    std::memcpy(v + 0, &r.ebx, 4);
    std::memcpy(v + 4, &r.edx, 4);
    std::memcpy(v + 8, &r.ecx, 4);
    return std::string(v);
}

static std::string ReadFeatures() {
    unsigned maxStd = Cpuid(0).eax;
    unsigned maxExt = Cpuid(0x80000000).eax;

    struct Flag { const char* name; unsigned leaf; int reg; unsigned bit; };
    static const Flag flags[] = {
        {"MMX",     0x1,        3, 23}, {"SSE",     0x1,        3, 25},
        {"SSE2",    0x1,        3, 26}, {"SSE3",    0x1,        2,  0},
        {"SSSE3",   0x1,        2,  9}, {"SSE4.1",  0x1,        2, 19},
        {"SSE4.2",  0x1,        2, 20}, {"AES-NI",  0x1,        2, 25},
        {"RDRAND",  0x1,        2, 30}, {"FMA3",    0x1,        2, 12},
        {"AVX",     0x1,        2, 28}, {"BMI1",    0x7,        1,  3},
        {"BMI2",    0x7,        1,  8}, {"AVX2",    0x7,        1,  5},
        {"AVX512F", 0x7,        1, 16}, {"SSE4a",   0x80000001, 2,  6},
        {"XOP",     0x80000001, 2, 11},
    };

    std::string out;
    for (const auto& f : flags) {
        unsigned maxLeaf = (f.leaf < 0x80000000) ? maxStd : maxExt;
        if (f.leaf > maxLeaf) continue;
        CpuId r = Cpuid(f.leaf);
        unsigned v = (f.reg == 0) ? r.eax : (f.reg == 1) ? r.ebx
                   : (f.reg == 2) ? r.ecx : r.edx;
        if (v & (1u << f.bit)) {
            if (!out.empty()) out += ' ';
            out += f.name;
        }
    }
    return out;
}

static std::vector<CacheInfo> ReadCaches() {
    std::vector<CacheInfo> out;
    unsigned maxStd = Cpuid(0).eax;
    unsigned maxExt = Cpuid(0x80000000).eax;

    unsigned leaf = 0x4;
    if (maxStd < 0x4) {
        if (maxExt < 0x8000001D) return out;
        leaf = 0x8000001D;
    }

    for (unsigned sub = 0; sub < 16; ++sub) {
        CpuId r = Cpuid(leaf, sub);
        unsigned type = r.eax & 0x1F;
        if (type == 0) break;

        CacheInfo ci;
        unsigned level = (r.eax >> 5) & 0x7;
        ci.ways     = (int)((r.ebx >> 22) & 0x3FF) + 1;
        int parts   = (int)((r.ebx >> 12) & 0x3FF) + 1;
        ci.lineSize = (int)(r.ebx & 0xFFF) + 1;
        ci.sets     = (int)r.ecx + 1;
        ci.sizeKB   = (std::size_t)ci.ways * parts * ci.lineSize * ci.sets / 1024;

        const char* kind = type == 1 ? " Data" : type == 2 ? " Instruction" : " Unified";
        ci.name = "L" + std::to_string(level) + kind;
        out.push_back(ci);
    }
    return out;
}

// ---------- Registry ----------

static std::string RegStr(HKEY root, const char* path, const char* value) {
    char buf[512]{};
    DWORD sz = sizeof(buf);
    if (RegGetValueA(root, path, value, RRF_RT_REG_SZ, nullptr, buf, &sz)
        == ERROR_SUCCESS)
        return std::string(buf);
    return {};
}

static unsigned RegDword(HKEY root, const char* path, const char* value) {
    DWORD v = 0, sz = sizeof(v);
    if (RegGetValueA(root, path, value, RRF_RT_REG_DWORD, nullptr, &v, &sz)
        == ERROR_SUCCESS)
        return v;
    return 0;
}

// ---------- SMBIOS via GetSystemFirmwareTable('RSMB') ----------

static constexpr UINT32 kSmbiosSig = 0x52534D42; // 'R','S','M','B'

static uint16_t Rd16(const uint8_t* p) {
    return (uint16_t)(p[0] | (p[1] << 8));
}

static std::string SmbStr(const uint8_t* buf, size_t strOff, size_t end, uint8_t idx) {
    if (idx == 0 || strOff >= end) return {};
    size_t p = strOff;
    int n = 1;
    while (p < end) {
        if (buf[p] == 0) break;
        size_t s = p;
        while (p < end && buf[p] != 0) ++p;
        if (n == idx)
            return std::string(reinterpret_cast<const char*>(buf + s), p - s);
        ++n;
        if (p < end) ++p;
    }
    return {};
}

// Collect all strings for a structure (used for SMBIOS type 12).
static std::vector<std::string> SmbAllStrings(const uint8_t* buf, size_t strOff, size_t end) {
    std::vector<std::string> out;
    size_t p = strOff;
    while (p < end && buf[p] != 0) {
        size_t s = p;
        while (p < end && buf[p] != 0) ++p;
        out.emplace_back(reinterpret_cast<const char*>(buf + s), p - s);
        if (p < end) ++p;
    }
    return out;
}

static std::string MemTypeStr(uint8_t t) {
    switch (t) {
    case 0x12: return "DDR";
    case 0x13: return "DDR2";
    case 0x18: return "DDR3";
    case 0x1A: return "DDR4";
    case 0x1B: return "LPDDR";
    case 0x1C: return "LPDDR2";
    case 0x1D: return "LPDDR3";
    case 0x1E: return "LPDDR4";
    case 0x20: return "HBM";
    case 0x21: return "HBM2";
    case 0x22: return "DDR5";
    case 0x23: return "LPDDR5";
    default:   return {};
    }
}

static std::string FormFactorStr(uint8_t t) {
    switch (t) {
    case 0x08: return "DIMM";
    case 0x09: return "SODIMM";
    default:   return {};
    }
}

static std::string TypeDetailStr(uint16_t td) {
    std::string out;
    auto add = [&](const char* s) { if (!out.empty()) out += ", "; out += s; };
    if (td & (1u << 7))  add("Synchronous");
    if (td & (1u << 13)) add("Registered");
    if (td & (1u << 14)) add("Unbuffered");
    return out;
}

static std::string MemArrayLocStr(uint8_t v) {
    switch (v) {
    case 0x01: return "Other";
    case 0x02: return "Unknown";
    case 0x03: return "System board / motherboard";
    case 0x0A: return "ISA add-on card";
    case 0x0C: return "PCI add-on card";
    case 0x14: return "Proprietary slot";
    default:   return {};
    }
}

static std::string MemArrayUseStr(uint8_t v) {
    switch (v) {
    case 0x01: return "Other";
    case 0x02: return "Unknown";
    case 0x03: return "System memory";
    case 0x04: return "Video memory";
    case 0x05: return "Flash memory";
    default:   return {};
    }
}

static std::string MemArrayEccStr(uint8_t v) {
    switch (v) {
    case 0x01: return "Other";
    case 0x02: return "Unknown";
    case 0x03: return "None";
    case 0x04: return "Parity";
    case 0x05: return "Single-bit ECC";
    case 0x06: return "Multi-bit ECC";
    case 0x07: return "CRC";
    default:   return {};
    }
}

static std::string ChannelModeName(int n) {
    switch (n) {
    case 1:  return "Single";
    case 2:  return "Dual";
    case 3:  return "Triple";
    case 4:  return "Quad";
    case 6:  return "Hexa";
    case 8:  return "Octa";
    default: return std::to_string(n) + "-channel";
    }
}

// Module size: WORD at 0x0C (bit 15 = KB units), extended DWORD at 0x1F (2.7+), bits 30:0 = MB.
static int DimmSize(const uint8_t* f, uint8_t length) {
    uint16_t raw = Rd16(f + 0x0C);
    if (raw == 0x7FFF && length >= 0x23) {
        uint32_t ext = (uint32_t)f[0x1F] | ((uint32_t)f[0x20] << 8)
                     | ((uint32_t)f[0x21] << 16) | ((uint32_t)f[0x22] << 24);
        return (int)(ext & 0x7FFFFFFFu);
    }
    if (raw == 0) return 0;
    return (raw & 0x8000) ? (int)((raw & 0x7FFF) / 1024) : (int)(raw & 0x7FFF);
}

// Channel count from SMBIOS Device Set values (type 17, offset 0x0F):
// modules sharing a nonzero set number sit on the same channel.
static void ComputeChannels(CpuInfo& c) {
    c.memChannels = 0;
    c.memChannelMode.clear();
    c.memChannelNote.clear();
    if (c.dimms.empty()) {
        c.memChannelMode = "n/a";
        return;
    }

    std::vector<uint16_t> sets;
    bool anyNonZero = false;
    for (const auto& d : c.dimms) {
        if (d.deviceSet == 0) continue;
        anyNonZero = true;
        if (std::find(sets.begin(), sets.end(), d.deviceSet) == sets.end())
            sets.push_back(d.deviceSet);
    }

    if (anyNonZero) {
        // Devices with a set number may form pairs; single devices form
        // their own channel. Count: one channel per distinct set, plus
        // one channel per module with set == 0 that is populated.
        int singletons = 0;
        for (const auto& d : c.dimms)
            if (d.deviceSet == 0) ++singletons;
        c.memChannels = (int)sets.size() + singletons;
        c.memChannelNote = "from SMBIOS Device Set";
    } else {
        // Firmware did not fill Device Set (common on many boards).
        // Fall back to a heuristic on populated module count.
        if (c.dimms.size() == 1) {
            c.memChannels = 1;
            c.memChannelNote = "one module populated";
        } else {
            c.memChannels = 0;
            c.memChannelNote = "unknown (SMBIOS Device Set not filled)";
        }
    }

    c.memChannelMode = c.memChannels > 0 ? ChannelModeName(c.memChannels) : "Unknown";
}

// SMBIOS type 17 layout (DSP0139):
// 08h Total Width, 0Ah Data Width, 0Ch Size, 0Eh Form Factor, 0Fh Device Set,
// 10h Device Locator, 11h Bank Locator, 12h Memory Type, 13h Type Detail,
// 15h Speed, 17h Manufacturer, 18h Serial, 19h Asset Tag, 1Ah Part Number,
// 1Eh Attributes (2.3+), 1Fh Extended Size (2.7+), 23h Configured Speed (2.8+),
// 25h/27h/29h Min/Max/Configured Voltage (2.8+)
static void ParseSmbios(CpuInfo& c) {
    UINT32 need = GetSystemFirmwareTable(kSmbiosSig, 0, nullptr, 0);
    if (need < 8) return;
    std::vector<uint8_t> buf(need);
    if (GetSystemFirmwareTable(kSmbiosSig, 0, buf.data(), need) < 8) return;

    c.smbiosMajor = buf[1];
    c.smbiosMinor = buf[2];
    uint32_t len;
    std::memcpy(&len, &buf[4], 4);
    size_t end = std::min<size_t>(buf.size(), 8 + len);
    size_t off = 8;

    while (off + 4 <= end) {
        uint8_t type = buf[off];
        if (type == 127) break;
        uint8_t length = buf[off + 1];
        if (length < 4 || off + length > end) break;

        const uint8_t* f = buf.data() + off;
        size_t strOff = off + length;
        auto str = [&](uint8_t i) { return SmbStr(buf.data(), strOff, end, i); };

        switch (type) {
        case 0: // BIOS
            if (length >= 0x12) {
                c.biosVendor  = str(f[0x04]);
                c.biosVersion = str(f[0x05]);
                c.biosDate    = str(f[0x08]);
            }
            break;

        case 1: // System
            if (length >= 0x08) {
                c.systemMfr     = str(f[0x04]);
                c.systemProduct = str(f[0x05]);
                c.systemVersion = str(f[0x06]);
            }
            break;

        case 2: // Baseboard
            if (length >= 0x08) {
                c.boardMfr     = str(f[0x04]);
                c.boardModel   = str(f[0x05]);
                c.boardVersion = str(f[0x06]);
            }
            if (length >= 0x09)
                c.boardSerial = str(f[0x07]);
            break;

        case 4: // Processor
            if (length >= 0x16) {
                c.cpuSocket        = str(f[0x04]);
                c.cpuSmbiosMaxMHz  = Rd16(f + 0x14);
                c.cpuSmbiosCurMHz  = Rd16(f + 0x16);
            }
            break;

        case 12: // System Configuration Options
            c.bios.configOptions = SmbAllStrings(buf.data(), strOff, end);
            break;

        case 13: // BIOS Language
            if (length >= 0x16) {
                uint8_t count = f[0x04];
                for (uint8_t i = 1; i <= count; ++i) {
                    std::string s = str(i);
                    if (!s.empty()) c.bios.langInstalled.push_back(s);
                }
                c.bios.langCurrent = str(f[0x15]);
            }
            break;

        case 16: { // Physical Memory Array
            if (length < 0x0F) break;
            MemArrayInfo a;
            a.location = MemArrayLocStr(f[0x04]);
            a.use      = MemArrayUseStr(f[0x05]);
            a.ecc      = MemArrayEccStr(f[0x06]);
            uint32_t cap;
            std::memcpy(&cap, f + 0x07, 4);
            if (cap == 0x80000000u && length >= 0x17) {
                unsigned long long ext;
                std::memcpy(&ext, f + 0x0F, 8);
                a.maxCapacityMB = ext >> 20;
            } else {
                a.maxCapacityMB = (unsigned long long)cap >> 10; // KB -> MB
            }
            a.slots = Rd16(f + 0x0D);
            c.memArray = a;
        } break;

        case 17: { // Memory Device
            if (length < 0x15) break;
            DimmInfo d;
            d.locator        = str(f[0x10]);
            d.bankLocator    = str(f[0x11]);
            d.memType        = MemTypeStr(f[0x12]);
            d.typeDetail     = TypeDetailStr(Rd16(f + 0x13));
            d.formFactor     = FormFactorStr(f[0x0E]);
            d.sizeMB         = DimmSize(f, length);
            d.totalWidthBits = Rd16(f + 0x08) == 0xFFFF ? 0 : Rd16(f + 0x08);
            d.dataWidthBits  = Rd16(f + 0x0A) == 0xFFFF ? 0 : Rd16(f + 0x0A);
            d.maxMTs         = Rd16(f + 0x15) == 0xFFFF ? 0 : Rd16(f + 0x15);
            d.manufacturer   = str(f[0x17]);
            d.serial         = str(f[0x18]);
            d.partNumber     = str(f[0x1A]);
            // Device Set: modules with the same nonzero number share a channel.
            if (length >= 0x11) {
                uint16_t ds = Rd16(f + 0x0F);
                d.deviceSet = (ds == 0xFFFF) ? 0 : ds;
            }
            if (length >= 0x1F)
                d.ranks = f[0x1E] & 0xF;
            if (length >= 0x25) {
                unsigned cs = Rd16(f + 0x23);
                d.confMTs = (cs == 0xFFFF) ? 0 : cs;
            }
            if (length >= 0x2B) {
                d.minVoltageMv  = Rd16(f + 0x25);
                d.maxVoltageMv  = Rd16(f + 0x27);
                d.confVoltageMv = Rd16(f + 0x29);
            }
            if (d.sizeMB > 0)
                c.dimms.push_back(d);
        } break;

        default:
            break;
        }

        // Move to the next structure (skip string list and terminating zero).
        size_t q = strOff;
        while (q + 1 < end && !(buf[q] == 0 && buf[q + 1] == 0)) ++q;
        off = q + 2;
        if (off >= end) break;
    }

    ComputeChannels(c);
}

// ---------- UEFI NVRAM ----------

typedef DWORD (WINAPI *GetFwVarExFn)(LPCWSTR, LPCWSTR, PVOID, DWORD, DWORD*);

static GetFwVarExFn GetFwVarEx() {
    static GetFwVarExFn fn = nullptr;
    if (!fn) {
        HMODULE k32 = GetModuleHandleW(L"kernel32.dll");
        if (k32)
            fn = (GetFwVarExFn)GetProcAddress(k32, "GetFirmwareEnvironmentVariableExW");
    }
    return fn;
}

// Enable the privilege needed to read firmware environment variables.
static bool EnableSystemEnvPrivilege() {
    HANDLE tok = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(),
                          TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &tok))
        return false;
    TOKEN_PRIVILEGES tp{};
    if (!LookupPrivilegeValueA(nullptr, "SeSystemEnvironmentPrivilege",
                               &tp.Privileges[0].Luid)) {
        CloseHandle(tok);
        return false;
    }
    tp.PrivilegeCount = 1;
    tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    AdjustTokenPrivileges(tok, FALSE, &tp, 0, nullptr, nullptr);
    bool ok = GetLastError() == ERROR_SUCCESS;
    CloseHandle(tok);
    return ok;
}

static std::vector<uint8_t> ReadEfiVar(const std::wstring& name) {
    static constexpr wchar_t kGuid[] =
        L"{8be4df61-93ca-11d2-aa0d-00e098032b8c}";
    GetFwVarExFn fn = GetFwVarEx();
    if (!fn) return {};

    std::vector<uint8_t> buf(4096);
    DWORD n = fn(name.c_str(), kGuid, buf.data(), (DWORD)buf.size(), nullptr);
    if (n == 0 || n > buf.size()) return {};
    buf.resize(n);
    return buf;
}

static std::string Utf16ToUtf8(const uint8_t* p, size_t maxBytes) {
    std::wstring w;
    for (size_t i = 0; i + 1 < maxBytes; i += 2) {
        wchar_t c = (wchar_t)(p[i] | (p[i + 1] << 8));
        if (!c) break;
        w.push_back(c);
    }
    if (w.empty()) return {};
    int need = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(),
                                   nullptr, 0, nullptr, nullptr);
    if (need <= 0) return {};
    std::string s((size_t)need, 0);
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), need,
                        nullptr, nullptr);
    return s;
}

static BootEntry ParseLoadOption(const std::vector<uint8_t>& d) {
    BootEntry e;
    if (d.size() < 6) return e;
    uint32_t attr = (uint32_t)d[0] | ((uint32_t)d[1] << 8)
                  | ((uint32_t)d[2] << 16) | ((uint32_t)d[3] << 24);
    e.active = (attr & 0x1u) != 0;
    e.name = Utf16ToUtf8(d.data() + 6, d.size() - 6);
    return e;
}

static void ReadUefiBoot(BiosInfo& b) {
    unsigned pef = RegDword(HKEY_LOCAL_MACHINE,
                            "SYSTEM\\CurrentControlSet\\Control", "PEFirmwareType");
    if (pef == 2) b.firmwareType = "UEFI";
    else if (pef == 1) b.firmwareType = "Legacy BIOS";
    else b.firmwareType = "Unknown";

    if (b.firmwareType == "UEFI") {
        unsigned st = RegDword(HKEY_LOCAL_MACHINE,
                               "SYSTEM\\CurrentControlSet\\Control\\SecureBoot\\State",
                               "UEFISecureBootEnabled");
        b.secureBoot = st == 1 ? "Enabled" : st == 0 ? "Disabled" : "n/a";
    } else {
        b.secureBoot = "n/a";
    }

    if (!EnableSystemEnvPrivilege()) {
        b.efiError = "Run as Administrator to read UEFI boot entries";
        return;
    }

    auto order = ReadEfiVar(L"BootOrder");
    if (order.empty()) {
        b.efiError = "BootOrder not found (not UEFI or access denied)";
        return;
    }
    b.efiReadable = true;

    std::vector<unsigned> ids;
    for (size_t i = 0; i + 1 < order.size(); i += 2)
        ids.push_back((unsigned)order[i] | ((unsigned)order[i + 1] << 8));

    {
        char b4[8];
        std::string s;
        for (size_t i = 0; i < ids.size(); ++i) {
            std::snprintf(b4, sizeof b4, "%04X", ids[i]);
            if (i) s += ", ";
            s += b4;
        }
        b.bootOrder = s;
    }

    for (unsigned id : ids) {
        wchar_t var[16];
        std::swprintf(var, 16, L"Boot%04X", id);
        auto d = ReadEfiVar(var);
        char numA[16];
        std::snprintf(numA, sizeof numA, "Boot%04X", id);
        BootEntry e;
        e.id = numA;
        if (d.empty()) {
            e.name = "(not present in NVRAM)";
            e.active = false;
        } else {
            e = ParseLoadOption(d);
            e.id = numA;
        }
        if (e.name.empty()) e.name = "(unnamed)";
        b.bootEntries.push_back(e);
    }
}

// ---------- Topology ----------

static void ReadTopology(unsigned& sockets, unsigned& phys, unsigned& logical) {
    sockets = phys = logical = 0;
    ULONG len = 0;
    GetLogicalProcessorInformationEx(RelationProcessorCore, nullptr, &len);
    if (len == 0) return;
    std::vector<char> buf(len);
    auto* p = reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>(buf.data());
    if (!GetLogicalProcessorInformationEx(RelationProcessorCore, p, &len)) return;
    SIZE_T off = 0;
    while (off < len) {
        auto* e = reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>(buf.data() + off);
        if (e->Relationship == RelationProcessorCore) {
            ++phys;
            logical += (unsigned)std::popcount(e->Processor.GroupMask[0].Mask);
        }
        off += e->Size;
    }
    len = 0;
    GetLogicalProcessorInformationEx(RelationProcessorPackage, nullptr, &len);
    if (len == 0) return;
    buf.assign(len, 0);
    if (!GetLogicalProcessorInformationEx(RelationProcessorPackage,
        reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>(buf.data()), &len)) return;
    off = 0;
    while (off < len) {
        auto* e = reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>(buf.data() + off);
        if (e->Relationship == RelationProcessorPackage) ++sockets;
        off += e->Size;
    }
}

// ---------- Clocks: per core ----------

static void ReadCoreClocks(std::vector<CoreClock>& out) {
    struct PPInfo {
        ULONG Number, MaxMhz, CurrentMhz, MhzLimit, MaxIdleState, CurrentIdleState;
    };
    unsigned n = std::max<unsigned>(1, GetActiveProcessorCount(ALL_PROCESSOR_GROUPS));
    std::vector<PPInfo> buf(n);
    LONG st = CallNtPowerInformation(POWER_INFORMATION_LEVEL(11), nullptr, 0,
                                     buf.data(), (ULONG)(buf.size() * sizeof(PPInfo)));
    if (st != 0) { out.clear(); return; }
    out.clear();
    for (const auto& p : buf)
        out.push_back(CoreClock{ p.Number, p.MaxMhz, (double)p.CurrentMhz });
}

static double ReadTscMHz() {
    LARGE_INTEGER f{}, t0{}, t1{};
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t0);
#if defined(__x86_64__) || defined(_M_X64)
    unsigned long long c0 = cmi_rdtsc();
#else
    unsigned long long c0 = __rdtsc();
#endif
    Sleep(200);
    QueryPerformanceCounter(&t1);
#if defined(__x86_64__) || defined(_M_X64)
    unsigned long long c1 = cmi_rdtsc();
#else
    unsigned long long c1 = __rdtsc();
#endif
    double s = double(t1.QuadPart - t0.QuadPart) / double(f.QuadPart);
    return s > 0.0 ? double(c1 - c0) / s / 1e6 : 0.0;
}

// ---------- Cache topology: which logical CPUs share each cache ----------

static std::string RangeStr(const std::vector<unsigned>& v) {
    if (v.empty()) return "n/a";
    std::string s;
    size_t i = 0;
    while (i < v.size()) {
        size_t j = i;
        while (j + 1 < v.size() && v[j + 1] == v[j] + 1) ++j;
        char b[32];
        if (j > i) std::snprintf(b, sizeof b, "%u-%u", v[i], v[j]);
        else       std::snprintf(b, sizeof b, "%u", v[i]);
        if (!s.empty()) s += ", ";
        s += b;
        i = j + 1;
    }
    return s;
}

static void ReadCacheTopology(CpuInfo& c) {
    ULONG len = 0;
    GetLogicalProcessorInformationEx(RelationCache, nullptr, &len);
    if (len == 0) return;
    std::vector<char> buf(len);
    auto* p = reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>(buf.data());
    if (!GetLogicalProcessorInformationEx(RelationCache, p, &len)) return;

    // Compute the base logical CPU index for each processor group.
    std::vector<unsigned> groupBase;
    unsigned acc = 0;
    for (unsigned g = 0; g < 64; ++g) {
        WORD n = GetActiveProcessorCount((WORD)g);
        if (n == 0) break;
        groupBase.push_back(acc);
        acc += n;
    }
    if (groupBase.empty()) groupBase.push_back(0);

    SIZE_T off = 0;
    while (off < len) {
        auto* e = reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>(buf.data() + off);
        if (e->Relationship == RelationCache) {
            const auto& cd = e->Cache;
            const auto& gm = cd.GroupMask;
            unsigned base = groupBase[std::min<size_t>((size_t)gm.Group, groupBase.size() - 1)];

            std::vector<unsigned> procs;
            unsigned long long mask = gm.Mask;
            for (unsigned b = 0; b < 64; ++b)
                if (mask & (1ull << b)) procs.push_back(base + b);

            const char* kind = cd.Type == CacheData        ? " Data"
                             : cd.Type == CacheInstruction ? " Instruction"
                             : cd.Type == CacheTrace       ? " Trace" : " Unified";
            CacheTopology t;
            t.name = "L" + std::to_string(cd.Level) + kind;
            t.sizeKB = cd.CacheSize / 1024;
            t.lineSize = cd.LineSize;
            t.ways = cd.Associativity == 0xFFFFFFFFu ? -1 : (int)cd.Associativity;
            t.sharedBy = RangeStr(procs);

            bool dup = false;
            for (const auto& x : c.cacheTopology)
                if (x.name == t.name && x.sizeKB == t.sizeKB && x.sharedBy == t.sharedBy)
                    { dup = true; break; }
            if (!dup) c.cacheTopology.push_back(t);
        }
        off += e->Size;
    }
}

// ---------- Memory / GPU / OS ----------

static void ReadMemory(unsigned long long& totalMB, unsigned long long& freeMB) {
    MEMORYSTATUSEX ms{ .dwLength = sizeof(ms) };
    if (GlobalMemoryStatusEx(&ms)) {
        totalMB = ms.ullTotalPhys >> 20;
        freeMB  = ms.ullAvailPhys  >> 20;
    }
}

static void ReadGpus(CpuInfo& c) {
    static const char* kClass =
        "SYSTEM\\CurrentControlSet\\Control\\Class\\"
        "{4d36e968-e325-11ce-bfc1-08002be10318}";
    HKEY base;
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, kClass, 0, KEY_READ, &base) != ERROR_SUCCESS)
        return;

    for (DWORD i = 0; ; ++i) {
        char name[64];
        DWORD nlen = sizeof(name);
        LONG r = RegEnumKeyExA(base, i, name, &nlen, nullptr, nullptr, nullptr, nullptr);
        if (r == ERROR_NO_MORE_ITEMS) break;
        if (r != ERROR_SUCCESS || nlen == 0) break;
        if (name[0] < '0' || name[0] > '9') continue;

        std::string sub = std::string(kClass) + "\\" + name;
        HKEY k;
        if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, sub.c_str(), 0, KEY_READ, &k) != ERROR_SUCCESS)
            continue;

        GpuInfo g;
        g.name = RegStr(k, "", "DriverDesc");
        g.driverVersion = RegStr(k, "", "DriverVersion");

        uint8_t raw[8]{};
        DWORD sz = sizeof(raw), type = 0;
        if (RegQueryValueExA(k, "HardwareInformation.qwMemorySize", nullptr,
                             &type, raw, &sz) == ERROR_SUCCESS && sz > 0) {
            unsigned long long vram = 0;
            for (DWORD b = 0; b < sz && b < 8; ++b)
                vram |= (unsigned long long)raw[b] << (8 * b);
            g.vramMB = vram >> 20;
        }

        if (!g.name.empty())
            c.gpus.push_back(g);
        RegCloseKey(k);
    }
    RegCloseKey(base);
}

static void ReadOs(CpuInfo& c) {
    const char* cv = "SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion";
    c.osName = RegStr(HKEY_LOCAL_MACHINE, cv, "ProductName");
    std::string build    = RegStr(HKEY_LOCAL_MACHINE, cv, "CurrentBuildNumber");
    std::string display  = RegStr(HKEY_LOCAL_MACHINE, cv, "DisplayVersion");
    unsigned    ubr      = RegDword(HKEY_LOCAL_MACHINE, cv, "UBR");
    c.osVersion = "Build " + build + "." + std::to_string(ubr)
                + (display.empty() ? "" : " (" + display + ")");
}

// ---------- Temperature / SPD storage ----------

// Temps refresh on every dynamic tick; SPD is read once (a full DDR5 read
// is hundreds of SMBus transactions and the data is static).
static std::vector<temp::Reading> gTemps;
static std::vector<spd::Info>     gSpd;
static int gSpdRetries = 5; // retry for the first few ticks (e.g. started non-elevated)

const std::vector<temp::Reading>& CpuTemps() { return gTemps; }
const std::vector<spd::Info>&     CpuSpd()   { return gSpd; }

// ---------- Public API ----------

CpuInfo CollectCpuInfo() {
    CpuInfo c;
    c.vendor = ReadVendor();
    c.brand  = ReadBrand();

    CpuId r1 = Cpuid(1);
    unsigned baseFamily = (r1.eax >> 8) & 0xF;
    unsigned baseModel  = (r1.eax >> 4) & 0xF;
    c.stepping      = r1.eax & 0xF;
    unsigned extFam = (r1.eax >> 20) & 0xFF;
    unsigned extMod = (r1.eax >> 16) & 0xF;
    c.displayFamily = baseFamily == 0xF ? baseFamily + extFam : baseFamily;
    c.displayModel  = (baseFamily == 0xF || baseFamily == 0x6)
                      ? (extMod << 4) | baseModel : baseModel;
    c.family = c.displayFamily;
    c.model  = c.displayModel;

    CpuId r8 = Cpuid(0x80000008);
    c.physAddrBits = r8.eax & 0xFF;
    c.virtAddrBits = (r8.eax >> 8) & 0xFF;

    c.features = ReadFeatures();
    c.caches   = ReadCaches();

    ReadTopology(c.sockets, c.physicalCores, c.logicalCores);
    c.hyperThreading = c.physicalCores > 0 && c.logicalCores > c.physicalCores;

    ReadCoreClocks(c.coreClocks);
    if (!c.coreClocks.empty()) {
        c.maxMHz = c.coreClocks[0].maxMHz;
        c.curMHz = c.coreClocks[0].curMHz;
    }
    c.tscMHz = ReadTscMHz();

    ReadCacheTopology(c);

    c.baseMHz = RegDword(HKEY_LOCAL_MACHINE,
        "HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", "~MHz");

    ParseSmbios(c);
    ReadUefiBoot(c.bios);
    ReadGpus(c);
    ReadOs(c);
    ReadMemory(c.ramTotalMB, c.ramFreeMB);
    live::Start(c.baseMHz);   // background sampler: real clocks + per-core load
    c.RefreshDynamic();
    return c;
}

void CpuInfo::RefreshDynamic() {
    // Live clocks and load come from the background sampler (live.cpp):
    // per-core usage from NtQuerySystemInformation deltas, per-core
    // frequency from APERF/MPERF MSR deltas scaled by the base clock.
    // The old CallNtPowerInformation CurrentMhz is a requested P-state
    // and often stays pinned at MaxMhz - that is why the values never
    // moved before.
    live::Snapshot ls = live::Get();
    cpuUsage = ls.cpuUsage;
    if (!ls.cores.empty()) {
        coreClocks.clear();
        for (const auto& cs : ls.cores)
            coreClocks.push_back(CoreClock{ cs.number, cs.maxMHz, (double)cs.curMHz });
        maxMHz = ls.cores[0].maxMHz;
        if (ls.cores[0].curMHz > 0) curMHz = ls.cores[0].curMHz;
    }

    unsigned long long total = 0, freeB = 0;
    ReadMemory(total, freeB);
    ramTotalMB = total;
    ramFreeMB  = freeB;

    // One-time driver init (no-op when already initialized; records an
    // error string when not elevated, temps/SPD then fall back gracefully).
    static bool kernelTried = false;
    if (!kernelTried) {
        kernelTried = true;
        gKernel.Init();
    }

    // Temps: every tick (MSR read / two PCI writes - cheap).
    temp::Refresh(*this, gTemps);

    // SPD: once. A full DDR5 module read is 256 word transactions per slot;
    // doing that on a 0.5 s tick would stall the SMBus and the UI thread.
    if (gSpd.empty() && gSpdRetries > 0) {
        --gSpdRetries;
        gSpd = spd::ReadAll();
    }
}
