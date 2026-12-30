#include "live.h"
#include "kernel/cmi_kernel.h"

#include <windows.h>
#include <powrprof.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <mutex>
#include <thread>

namespace live {

// ---------- NtQuerySystemInformation: per-processor idle/kernel/user ----------

typedef LONG NTSTATUS;

typedef struct _PROC_PERF_INFO {
    LARGE_INTEGER IdleTime;
    LARGE_INTEGER KernelTime;
    LARGE_INTEGER UserTime;
    LARGE_INTEGER DpcTime;
    LARGE_INTEGER InterruptTime;
    ULONG         Reserved[2];
} PROC_PERF_INFO;   // 48 bytes per logical processor

typedef NTSTATUS (NTAPI* FnNtQuerySystemInformation)(ULONG, PVOID, ULONG, PULONG);

static const ULONG kSystemProcessorPerformanceInformation = 8;
static FnNtQuerySystemInformation NtQuery = nullptr;

static void InitNtQuery() {
    HMODULE nt = GetModuleHandleW(L"ntdll.dll");
    if (nt)
        NtQuery = (FnNtQuerySystemInformation)GetProcAddress(
            nt, "NtQuerySystemInformation");
}

static bool ReadPerfInfo(std::vector<PROC_PERF_INFO>& out) {
    if (!NtQuery) return false;
    unsigned n = GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
    if (n == 0 || n > 1024) return false;
    out.assign(n, PROC_PERF_INFO{});
    ULONG ret = 0;
    NTSTATUS st = NtQuery(kSystemProcessorPerformanceInformation, out.data(),
                          (ULONG)(out.size() * sizeof(PROC_PERF_INFO)), &ret);
    return st == 0 && ret >= (ULONG)(out.size() * sizeof(PROC_PERF_INFO));
}

static double Li(const LARGE_INTEGER& v) {
    return (double)(unsigned long long)v.QuadPart;
}

// ---------- APERF/MPERF: real average frequency per core ----------

static const unsigned kMsrMperf = 0xE7;
static const unsigned kMsrAperf = 0xE8;
static unsigned gBaseMHz = 0;

static unsigned BaseMHz() {
    if (gBaseMHz) return gBaseMHz;
    DWORD v = 0, sz = sizeof(v);
    if (RegGetValueA(HKEY_LOCAL_MACHINE,
                     "HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0",
                     "~MHz", RRF_RT_REG_DWORD, nullptr, &v, &sz) == ERROR_SUCCESS)
        return v;
    return 0;
}

// Max frequency per core; also the clock fallback when the kernel driver
// is unavailable (its CurrentMhz is often a static requested P-state,
// which is exactly why APERF/MPERF is preferred when the driver is up).
static bool ReadPowerInfo(std::vector<CoreSample>& cores) {
    struct PPInfo {
        ULONG Number, MaxMhz, CurrentMhz, MhzLimit, MaxIdleState, CurrentIdleState;
    };
    unsigned n = std::max<unsigned>(1, GetActiveProcessorCount(ALL_PROCESSOR_GROUPS));
    std::vector<PPInfo> buf(n);
    if (CallNtPowerInformation(POWER_INFORMATION_LEVEL(11), nullptr, 0,
                               buf.data(), (ULONG)(buf.size() * sizeof(PPInfo))) != 0)
        return false;
    if (cores.empty()) cores.resize(n);
    for (unsigned i = 0; i < n && i < cores.size(); ++i) {
        cores[i].number = buf[i].Number;
        cores[i].maxMHz = buf[i].MaxMhz;
        if (!cores[i].curMHz)
            cores[i].curMHz = buf[i].CurrentMhz;
    }
    return true;
}

// ---------- Sampler thread ----------

static std::atomic<bool> gRun{ false };
static std::thread       gThread;
static std::mutex        gMtx;
static Snapshot          gSnap;

struct PrevMsr {
    std::vector<unsigned long long> aperf, mperf;
    bool valid = false;
};
static PrevMsr gPrevMsr;

static void Sample() {
    Snapshot snap;
    std::vector<CoreSample> cores;
    ReadPowerInfo(cores);

    unsigned n = (unsigned)cores.size();
    if (n == 0) return;

    // Real per-core usage from performance counter deltas.
    std::vector<PROC_PERF_INFO> cur;
    if (ReadPerfInfo(cur)) {
        static std::vector<PROC_PERF_INFO> prev;
        static bool havePrev = false;
        if (havePrev && prev.size() == cur.size()) {
            for (unsigned c = 0; c < n; ++c) {
                double dI = Li(cur[c].IdleTime)   - Li(prev[c].IdleTime);
                double dK = Li(cur[c].KernelTime) - Li(prev[c].KernelTime);
                double dU = Li(cur[c].UserTime)   - Li(prev[c].UserTime);
                double tot = dK + dU;           // kernel time includes idle
                double u = tot > 0 ? 100.0 * (1.0 - dI / tot) : 0.0;
                cores[c].usage = std::min(std::max(u, 0.0), 100.0);
            }
            snap.perCoreUsage = true;
        }
        prev = cur;
        havePrev = true;
    }

    // Real per-core frequency: APERF/MPERF deltas scaled by the base clock.
    if (gKernel.ok && BaseMHz() > 0) {
        PrevMsr* p = &gPrevMsr;
        std::vector<unsigned long long> a(n, 0), m(n, 0);
        for (unsigned c = 0; c < n; ++c) {
            a[c] = gKernel.Msr(c, kMsrAperf);
            m[c] = gKernel.Msr(c, kMsrMperf);
        }
        if (p->valid && p->aperf.size() == n) {
            bool any = false;
            for (unsigned c = 0; c < n; ++c) {
                unsigned long long dA = a[c] - p->aperf[c];
                unsigned long long dM = m[c] - p->mperf[c];
                if (dM > 0) {
                    double f = (double)BaseMHz() * (double)dA / (double)dM;
                    if (f >= 100.0 && f < 15000.0) {
                        cores[c].curMHz = (unsigned)f;
                        any = true;
                    }
                }
                // dM == 0: the core never left C0 during the interval -
                // keep the previous reading instead of inventing a value.
            }
            snap.perCoreMhz = any;
        }
        p->aperf = a;
        p->mperf = m;
        p->valid = true;
    }

    // Global usage (same GetSystemTimes math, now on the sampler thread).
    FILETIME id{}, ke{}, us{};
    static unsigned long long pI = 0, pK = 0, pU = 0;
    static bool haveGlobal = false;
    if (GetSystemTimes(&id, &ke, &us)) {
        auto to64 = [](const FILETIME& f) {
            return (unsigned long long)f.dwLowDateTime
                 | ((unsigned long long)f.dwHighDateTime << 32);
        };
        unsigned long long i = to64(id), k = to64(ke), u = to64(us);
        if (haveGlobal) {
            unsigned long long dI = i - pI;
            unsigned long long dK = k - pK;
            unsigned long long dU = u - pU;
            unsigned long long tot = dK + dU;
            if (tot)
                snap.cpuUsage = std::min(std::max(
                    100.0 * (1.0 - (double)dI / (double)tot), 0.0), 100.0);
        }
        pI = i; pK = k; pU = u;
        haveGlobal = true;
    }

    snap.cores = std::move(cores);
    {
        std::lock_guard<std::mutex> lk(gMtx);
        gSnap = std::move(snap);
    }
}

static void ThreadLoop() {
    while (gRun) {
        Sample();
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
    }
}

void Start(unsigned baseMHz) {
    if (gRun) return;
    gBaseMHz = baseMHz;
    InitNtQuery();
    gRun = true;
    try {
        gThread = std::thread(ThreadLoop);
        gThread.detach();
    } catch (...) {
        gRun = false;
    }
}

Snapshot Get() {
    std::lock_guard<std::mutex> lk(gMtx);
    return gSnap;
}

} // namespace live
