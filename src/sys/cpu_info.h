#pragma once
#include <string>
#include <vector>
#include <cstdint>

// Forward declarations: full headers live in their own .cpp files.
namespace temp { struct Reading; }
namespace spd   { struct Info;   }

struct CacheInfo {
    std::string name;     // "L1 Data", "L1 Instruction", "L2", "L3"
    std::size_t sizeKB = 0;
    int ways = 0;
    int lineSize = 0;
    int sets = 0;
};

// Clock information for a single logical core.
struct CoreClock {
    unsigned number = 0;
    unsigned maxMHz = 0;
    double   curMHz = 0.0;
};

// Cache sharing information from Windows topology data.
struct CacheTopology {
    std::string name;          // "L3 Unified"
    unsigned sizeKB = 0;
    int ways = 0;              // -1 = fully associative
    int lineSize = 0;
    std::string sharedBy;      // e.g. "0-7, 16-23"
};

struct DimmInfo {
    std::string locator;        // Device Locator
    std::string bankLocator;    // Bank Locator
    int         sizeMB = 0;
    unsigned    maxMTs = 0;     // Maximum speed, MT/s
    unsigned    confMTs = 0;    // Configured speed, MT/s
    std::string memType;        // DDR4 / DDR5 / ...
    std::string typeDetail;     // Synchronous / Unbuffered / Registered
    std::string formFactor;     // DIMM / SODIMM
    std::string manufacturer;
    std::string partNumber;
    std::string serial;
    int         totalWidthBits = 0;
    int         dataWidthBits = 0;
    int         ranks = 0;      // 0 = unknown
    unsigned    minVoltageMv = 0, maxVoltageMv = 0, confVoltageMv = 0;
    uint16_t    deviceSet = 0;  // SMBIOS 0x0F: same nonzero value = same channel
};

// SMBIOS type 16: physical memory array.
struct MemArrayInfo {
    std::string location;
    std::string use;
    std::string ecc;
    unsigned long long maxCapacityMB = 0;
    unsigned slots = 0;
};

struct GpuInfo {
    std::string name;
    unsigned long long vramMB = 0;
    std::string driverVersion;
};

struct BootEntry {
    std::string id;             // "Boot0001"
    std::string name;           // "Windows Boot Manager"
    bool active = false;
};

struct BiosInfo {
    std::string firmwareType;    // UEFI / Legacy BIOS
    std::string secureBoot;      // Enabled / Disabled / n/a
    bool        efiReadable = false;
    std::string efiError;
    std::vector<BootEntry> bootEntries;
    std::string bootOrder;
    std::vector<std::string> configOptions;  // SMBIOS type 12
    std::string langCurrent;                 // SMBIOS type 13
    std::vector<std::string> langInstalled;
};

struct CpuInfo {
    // CPUID
    std::string vendor;
    std::string brand;
    unsigned family = 0, model = 0, stepping = 0;
    unsigned displayFamily = 0, displayModel = 0;
    std::string features;
    unsigned physAddrBits = 0, virtAddrBits = 0;
    std::vector<CacheInfo> caches;

    // Topology (Windows)
    unsigned sockets = 0;
    unsigned physicalCores = 0;
    unsigned logicalCores = 0;
    bool hyperThreading = false;

    // Clocks
    unsigned baseMHz = 0;
    unsigned maxMHz = 0;
    double   curMHz = 0.0;
    double   tscMHz = 0.0;
    std::vector<CoreClock> coreClocks;   // per-core, updated in the live section

    // Cache topology (which logical CPUs share each cache)
    std::vector<CacheTopology> cacheTopology;

    // SMBIOS
    std::string cpuSocket;
    unsigned cpuSmbiosMaxMHz = 0;
    unsigned cpuSmbiosCurMHz = 0;
    std::string boardMfr, boardModel, boardVersion, boardSerial;
    std::string systemMfr, systemProduct, systemVersion;
    std::string biosVendor, biosVersion, biosDate;
    unsigned smbiosMajor = 0, smbiosMinor = 0;

    // BIOS / firmware
    BiosInfo bios;

    // Memory
    unsigned long long ramTotalMB = 0, ramFreeMB = 0;
    std::vector<DimmInfo> dimms;
    MemArrayInfo memArray;
    int         memChannels  = 0;       // 1/2/4/..., 0 = unknown
    std::string memChannelMode;         // "Single" / "Dual" / "Quad" / ... / "Unknown"
    std::string memChannelNote;         // how the estimate was derived

    // GPU
    std::vector<GpuInfo> gpus;

    // OS
    std::string osName, osVersion;

    // Dynamic
    double cpuUsage = 0.0;

    void RefreshDynamic();
};

CpuInfo CollectCpuInfo();

// Accessors for live temperature and SPD data (filled by RefreshDynamic /
// a one-time SMBus scan). Defined in cpu_info.cpp; the returned vectors
// are empty when the kernel driver is unavailable (not run as Administrator).
const std::vector<temp::Reading>& CpuTemps();
const std::vector<spd::Info>&     CpuSpd();
