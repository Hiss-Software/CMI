#include "sys/cpu_info.h"
#include "sys/resource.h"
#include "sys/live.h"
#include "sys/temp.h"
#include "sys/spd.h"
#include "raylib.h"
#include "rlgl.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

static Font gUiFont{};
static Font gTitleFont{};

// ---------- Color palette ----------

static const Color COL_BG      {  10,  10,  12, 255 };
static const Color COL_HEADER  {  16,  16,  18, 255 };
static const Color COL_PANEL   {  22,  22,  26, 255 };
static const Color COL_PANEL2  {  30,  30,  36, 255 };
static const Color COL_ROWALT  {  27,  27,  32, 255 };
static const Color COL_TEXT    { 235, 235, 240, 255 };
static const Color COL_KEY     { 150, 152, 160, 255 };
static const Color COL_MUT     { 110, 112, 120, 255 };
static const Color COL_NEON    { 232, 255,   0, 255 };
static const Color COL_NEONDIM { 232, 255,   0,  70 };
static const Color COL_BORDER  {  55,  55,  62, 255 };
static const Color COL_BLACK   {   8,   8,   9, 255 };

// ---------- Text helpers ----------

static void Txt(const std::string& s, float x, float y, float size, Color c) {
    DrawTextEx(gUiFont, s.c_str(), { x, y }, size, 1.0f, c);
}

static void TxtTitle(const std::string& s, float x, float y, float size, Color c) {
    DrawTextEx(gTitleFont, s.c_str(), { x, y }, size, 1.0f, c);
}

// Simulated italic by skewing the title font.
static void TxtItalic(const std::string& s, float x, float y, float size, Color c) {
    rlPushMatrix();
    rlTranslatef(x, y, 0.0f);
    const float skew = -0.28f;
    const float m[16] = { 1, 0, 0, 0,  skew, 1, 0, 0,  0, 0, 1, 0,  0, 0, 0, 1 };
    rlMultMatrixf(m);
    DrawTextPro(gTitleFont, s.c_str(), { 0, 0 }, { 0, 0 }, 0.0f, size, 1.0f, c);
    rlPopMatrix();
}

static float TxtW(const std::string& s, float size) {
    return MeasureTextEx(gUiFont, s.c_str(), size, 1.0f).x;
}

static float TxtTitleW(const std::string& s, float size) {
    return MeasureTextEx(gTitleFont, s.c_str(), size, 1.0f).x;
}

static std::string Fit(const std::string& s, float size, float maxW) {
    if (maxW <= 0) return "";
    if (TxtW(s, size) <= maxW) return s;
    std::string t = s;
    while (!t.empty() && TxtW(t + "...", size) > maxW) t.pop_back();
    return t + "...";
}

static std::string FitTitle(const std::string& s, float size, float maxW) {
    if (maxW <= 0) return "";
    if (TxtTitleW(s, size) <= maxW) return s;
    std::string t = s;
    while (!t.empty() && TxtTitleW(t + "...", size) > maxW) t.pop_back();
    return t + "...";
}

static std::string MHzStr(double mhz) {
    if (mhz <= 0) return "n/a";
    char b[64];
    std::snprintf(b, sizeof b, "%.2f MHz (%.2f GHz)", mhz, mhz / 1000.0);
    return b;
}

static std::string Hex4(unsigned v) {
    char b[16];
    std::snprintf(b, sizeof b, "0x%X", v);
    return b;
}

static std::string MBStr(unsigned long long mb) {
    if (mb >= 1024 && mb % 1024 == 0)
        return std::to_string(mb / 1024) + " GB";
    return std::to_string(mb) + " MB";
}

// Codepoints used by the UI font: ASCII, Latin-1, Cyrillic, and common punctuation.
static std::vector<int> UiCodepoints() {
    std::vector<int> cps;
    for (int c = 0x20;   c <= 0x7E;   ++c) cps.push_back(c);
    for (int c = 0xA0;   c <= 0xFF;   ++c) cps.push_back(c);
    for (int c = 0x400;  c <= 0x45F;  ++c) cps.push_back(c);
    cps.push_back(0x2013); // en dash
    cps.push_back(0x2014); // em dash
    cps.push_back(0x2026); // ellipsis
    return cps;
}

static Font LoadUiFont() {
    std::printf("[font] LoadUiFont: enter\n"); std::fflush(stdout);
    std::vector<int> cps = UiCodepoints();

    if (res::LoadModule()) {
        std::printf("[font] resources.dll loaded\n"); std::fflush(stdout);
        std::vector<uint8_t> data = res::Data(IDR_FONT_EXO2);
        std::printf("[font] Exo2 blob: %zu bytes\n", data.size()); std::fflush(stdout);
        if (!data.empty()) {
            Font f = LoadFontFromMemory(".ttf", data.data(), (int)data.size(),
                                        64, cps.data(), (int)cps.size());
            std::printf("[font] Exo2 LoadFontFromMemory done, tex=%u\n", f.texture.id);
            std::fflush(stdout);
            if (f.texture.id != 0 && f.texture.id != GetFontDefault().texture.id)
                return f;
        }
    }

    const char* candidates[] = {
        "Exo2-VariableFont_wght.ttf",
        "C:/Windows/Fonts/segoeui.ttf",
        "C:/Windows/Fonts/arial.ttf",
        "C:/Windows/Fonts/consola.ttf",
    };
    Font fallback = GetFontDefault();
    for (const char* path : candidates) {
        std::printf("[font] trying %s\n", path); std::fflush(stdout);
        Font f = LoadFontEx(path, 64, cps.data(), (int)cps.size());
        if (f.texture.id != 0 && f.texture.id != fallback.texture.id) {
            std::printf("[font] loaded from file\n"); std::fflush(stdout);
            return f;
        }
    }
    return fallback;
}

static Font LoadTitleFont() {
    std::printf("[font] LoadTitleFont: enter\n"); std::fflush(stdout);
    if (res::LoadModule()) {
        std::vector<uint8_t> data = res::Data(IDR_FONT_ORBITRON);
        std::printf("[font] Orbitron blob: %zu bytes\n", data.size()); std::fflush(stdout);
        if (!data.empty()) {
            Font f = LoadFontFromMemory(".ttf", data.data(), (int)data.size(),
                                        48, nullptr, 0);
            std::printf("[font] Orbitron LoadFontFromMemory done, tex=%u\n", f.texture.id);
            std::fflush(stdout);
            if (f.texture.id != 0 && f.texture.id != GetFontDefault().texture.id)
                return f;
        }
    }
    Font f = LoadFontEx("Orbitron-VariableFont_wght.ttf", 48, nullptr, 0);
    return f.texture.id != 0 ? f : gUiFont;
}


// ---------- Fan animation ----------

// cx, cy: center; r: radius; angle: rotation in degrees; glow: 0..1
static void DrawFan(float cx, float cy, float r, float angle, float glow) {
    unsigned char ga = (unsigned char)(110 + 100 * glow);

    // Outer ring and background.
    DrawCircle((int)cx, (int)cy, r + 3, Color{ 28, 28, 34, 255 });
    DrawCircle((int)cx, (int)cy, r, COL_BG);
    DrawRing({ cx, cy }, r - 1.5f, r, 0.0f, 360.0f, 48,
             Color{ 232, 255, 0, ga });

    // Inner disc.
    DrawCircle((int)cx, (int)cy, r - 1.5f, Color{ 14, 14, 17, 255 });

    // Static radial lines behind the blades.
    for (int i = 0; i < 12; ++i) {
        float a = i * 30.0f * DEG2RAD;
        DrawLineEx({ cx + cosf(a) * r * 0.30f, cy + sinf(a) * r * 0.30f },
                   { cx + cosf(a) * (r - 1.5f), cy + sinf(a) * (r - 1.5f) },
                   1.2f, Color{ 48, 50, 34, 255 });
    }

    // Seven rotating blades.
    // aDeg: blade angle, lean: sweep toward the tip.
    auto blade = [&](float aDeg, unsigned char al) {
        const float lean = 55.0f;
        const float wRoot = 14.0f, wMid = 26.0f, wTip = 12.0f;
        const int N = 8;
        Vector2 lead[N + 1], trail[N + 1];
        for (int i = 0; i <= N; ++i) {
            float t = (float)i / N;
            float rho = (0.30f + (0.92f - 0.30f) * t) * r;
            float ang = aDeg * DEG2RAD + lean * DEG2RAD * t;
            float w = (wRoot + (wMid - wRoot) * sinf(PI * t)
                          + (wTip - wMid) * t) * DEG2RAD;
            lead[i]  = { cx + cosf(ang) * rho,
                         cy + sinf(ang) * rho };
            trail[i] = { cx + cosf(ang + w) * rho,
                         cy + sinf(ang + w) * rho };
        }
        Color bc{ 200, 228, 20, al };
        for (int i = 0; i < N; ++i) {
            DrawTriangle(lead[i], trail[i], lead[i + 1], bc);
            DrawTriangle(trail[i], trail[i + 1], lead[i + 1], bc);
        }
    };

    // Soft trail behind the blades.
    for (int i = 0; i < 7; ++i)
        blade(angle - 9.0f + i * (360.0f / 7), 38);

    // Main blades.
    for (int i = 0; i < 7; ++i)
        blade(angle + i * (360.0f / 7), 235);

    // Hub.
    DrawCircle((int)cx, (int)cy, r * 0.30f, Color{ 30, 30, 36, 255 });
    DrawCircleLines((int)cx, (int)cy, r * 0.30f, COL_NEON);
    DrawCircle((int)cx, (int)cy, r * 0.12f, COL_NEON);
    DrawCircle((int)(cx - r * 0.05f), (int)(cy - r * 0.05f), r * 0.05f,
               Color{ 255, 255, 215, 150 });
}

// ---------- Tab content model ----------

struct Block {
    int kind = 0;          // 0 = section, 1 = key/value, 2 = key/value + bar, 3 = table
    std::string key, val;
    double pct = 0;
    Color color{};
    std::vector<std::string> headers;
    std::vector<std::vector<std::string>> tableRows;
};

static std::vector<Block> BuildCpu(const CpuInfo& i) {
    std::vector<Block> b;
    auto sec = [&](const std::string& t) { b.push_back(Block{ 0, t, "", 0, {}, {}, {} }); };
    auto kv  = [&](const std::string& k, const std::string& v) {
        b.push_back(Block{ 1, k, v, 0, {}, {}, {} });
    };
    auto bar = [&](const std::string& k, double p, Color c) {
        b.push_back(Block{ 2, k, "", p, c, {}, {} });
    };

    sec("Processor");
    kv("Name", i.brand);
    kv("Vendor", i.vendor);
    kv("Socket", i.cpuSocket.empty() ? "n/a" : i.cpuSocket);
    kv("Family", Hex4(i.displayFamily));
    kv("Model", Hex4(i.displayModel));
    kv("Stepping", std::to_string(i.stepping));
    kv("Sockets", std::to_string(i.sockets));
    kv("Physical cores", std::to_string(i.physicalCores));
    kv("Logical cores", std::to_string(i.logicalCores));
    kv("Hyper-Threading", i.hyperThreading ? "Yes" : "No");
    kv("Address bits",
       std::to_string(i.physAddrBits) + " phys / " + std::to_string(i.virtAddrBits) + " virt");

    sec("Clock");
    kv("Base (registry)", std::to_string(i.baseMHz) + " MHz");
    kv("Current (core 0)", MHzStr(i.curMHz));
    kv("Max (power)", MHzStr(i.maxMHz));
    kv("Max (SMBIOS)", i.cpuSmbiosMaxMHz ? std::to_string(i.cpuSmbiosMaxMHz) + " MHz" : "n/a");
    kv("TSC estimate", MHzStr(i.tscMHz));

    if (!i.coreClocks.empty()) {
        live::Snapshot lv = live::Get();
        sec("Per-core frequency (live)");
        Block t{ 3, "", "", 0, {}, {}, {} };
        t.headers = { "Core", "Current", "Max", "Usage" };
        for (const auto& cc : i.coreClocks) {
            char cur[32], mx[32], ld[32];
            std::snprintf(cur, sizeof cur, "%.0f MHz", cc.curMHz);
            std::snprintf(mx, sizeof mx, "%u MHz", cc.maxMHz);
            double u = -1.0;
            if (lv.perCoreUsage && cc.number < lv.cores.size()
                && lv.cores[cc.number].number == cc.number)
                u = lv.cores[cc.number].usage;
            if (u >= 0.0) std::snprintf(ld, sizeof ld, "%d %%", (int)(u + 0.5));
            else          std::snprintf(ld, sizeof ld, "n/a");
            t.tableRows.push_back({ "#" + std::to_string(cc.number), cur, mx, ld });
        }
        b.push_back(t);
    }

    // Live temperatures: Intel per-core MSR, AMD Zen Tctl per CCD,
    // pre-Zen NB register, ACPI zones as the last resort (see temp.cpp).
    sec("Temperatures (live)");
    {
        const auto& temps = CpuTemps();
        if (temps.empty()) {
            kv("Info", "not available (run as Administrator)");
        } else {
            Block t{ 3, "", "", 0, {}, {}, {} };
            t.headers = { "Source", "Temperature" };
            for (const auto& r : temps) {
                char tv[32];
                std::snprintf(tv, sizeof tv, "%.1f C", r.celsius);
                t.tableRows.push_back({ r.label, tv });
            }
            b.push_back(t);
        }
    }

    sec("Load");
    bar("CPU usage", i.cpuUsage, COL_NEON);
    return b;
}

static std::vector<Block> BuildCaches(const CpuInfo& i) {
    std::vector<Block> b;
    auto sec = [&](const std::string& t) { b.push_back(Block{ 0, t, "", 0, {}, {}, {} }); };
    auto kv  = [&](const std::string& k, const std::string& v) {
        b.push_back(Block{ 1, k, v, 0, {}, {}, {} });
    };

    sec("Caches (CPUID geometry)");
    if (i.caches.empty()) {
        kv("Info", "not available via CPUID");
    } else {
        for (const auto& c : i.caches) {
            char s[96];
            std::snprintf(s, sizeof s, "%d KB, %d-way, %d B line, %d sets",
                          (int)c.sizeKB, c.ways, c.lineSize, c.sets);
            kv(c.name, s);
        }
    }

    if (!i.cacheTopology.empty()) {
        sec("Topology (per-core sharing, Windows)");
        Block t{ 3, "", "", 0, {}, {}, {} };
        t.headers = { "Cache", "Size", "Ways", "Line", "Used by logical CPUs" };
        for (const auto& t2 : i.cacheTopology) {
            char sz[32], ln[32];
            std::snprintf(sz, sizeof sz, "%u KB", t2.sizeKB);
            std::snprintf(ln, sizeof ln, "%d B", t2.lineSize);
            std::string w = t2.ways < 0 ? "full" : std::to_string(t2.ways);
            t.tableRows.push_back({ t2.name, sz, w, ln, t2.sharedBy });
        }
        b.push_back(t);
    }

    sec("Instruction sets");
    kv("Supported", i.features.empty() ? "n/a" : i.features);
    return b;
}

static std::vector<Block> BuildBoard(const CpuInfo& i) {
    std::vector<Block> b;
    auto sec = [&](const std::string& t) { b.push_back(Block{ 0, t, "", 0, {}, {}, {} }); };
    auto kv  = [&](const std::string& k, const std::string& v) {
        b.push_back(Block{ 1, k, v, 0, {}, {}, {} });
    };

    sec("Mainboard (SMBIOS " + std::to_string(i.smbiosMajor) + "."
        + std::to_string(i.smbiosMinor) + ")");
    kv("Manufacturer", i.boardMfr);
    kv("Model", i.boardModel);
    kv("Version", i.boardVersion);

    sec("System");
    kv("Manufacturer", i.systemMfr);
    kv("Product", i.systemProduct);
    kv("Version", i.systemVersion);

    sec("OS");
    kv("Name", i.osName);
    kv("Version", i.osVersion);
    return b;
}

static std::vector<Block> BuildBios(const CpuInfo& i) {
    std::vector<Block> b;
    auto sec = [&](const std::string& t) { b.push_back(Block{ 0, t, "", 0, {}, {}, {} }); };
    auto kv  = [&](const std::string& k, const std::string& v) {
        b.push_back(Block{ 1, k, v, 0, {}, {}, {} });
    };

    sec("Firmware");
    kv("Type", i.bios.firmwareType.empty() ? "Unknown" : i.bios.firmwareType);
    kv("Secure Boot", i.bios.secureBoot.empty() ? "n/a" : i.bios.secureBoot);
    kv("SMBIOS version",
       std::to_string(i.smbiosMajor) + "." + std::to_string(i.smbiosMinor));

    sec("BIOS");
    kv("Vendor", i.biosVendor);
    kv("Version", i.biosVersion);
    kv("Date", i.biosDate);

    sec("Boot entries (UEFI NVRAM)");
    if (!i.bios.efiReadable) {
        kv("Info", i.bios.efiError);
    } else {
        kv("Boot order", i.bios.bootOrder);
        Block t{ 3, "", "", 0, {}, {}, {} };
        t.headers = { "Entry", "Name", "Active" };
        for (const auto& e : i.bios.bootEntries)
            t.tableRows.push_back({ e.id, e.name, e.active ? "Yes" : "No" });
        b.push_back(t);
    }

    sec("System config options (SMBIOS type 12)");
    if (i.bios.configOptions.empty()) {
        kv("Info", "not provided by firmware");
    } else {
        for (size_t n = 0; n < i.bios.configOptions.size(); ++n)
            kv("Option " + std::to_string(n + 1), i.bios.configOptions[n]);
    }

    sec("BIOS languages (SMBIOS type 13)");
    kv("Current", i.bios.langCurrent.empty() ? "n/a" : i.bios.langCurrent);
    if (i.bios.langInstalled.empty()) {
        kv("Installed", "n/a");
    } else {
        std::string joined;
        for (size_t n = 0; n < i.bios.langInstalled.size(); ++n) {
            if (n) joined += ", ";
            joined += i.bios.langInstalled[n];
        }
        kv("Installed", joined);
    }
    return b;
}

static std::vector<Block> BuildMemory(const CpuInfo& i) {
    std::vector<Block> b;
    auto sec = [&](const std::string& t) { b.push_back(Block{ 0, t, "", 0, {}, {}, {} }); };
    auto kv  = [&](const std::string& k, const std::string& v) {
        b.push_back(Block{ 1, k, v, 0, {}, {}, {} });
    };
    auto bar = [&](const std::string& k, double p, Color c) {
        b.push_back(Block{ 2, k, "", p, c, {}, {} });
    };

    sec("Memory");
    kv("Total", MBStr(i.ramTotalMB));
    kv("Free", MBStr(i.ramFreeMB));
    if (i.ramTotalMB) {
        double used = 100.0 * (double)(i.ramTotalMB - i.ramFreeMB) / (double)i.ramTotalMB;
        bar("Usage", used, COL_NEON);
    }

    sec("Memory mode");
    {
        std::string ch = i.memChannelMode.empty() ? "n/a" : i.memChannelMode;
        if (i.memChannels > 0)
            ch += " (" + std::to_string(i.memChannels) + " channel"
                + (i.memChannels > 1 ? "s" : "") + ")";
        kv("Channel mode", ch);
        kv("Source", i.memChannelNote.empty() ? "n/a" : i.memChannelNote);
        // Populated vs total slots, when the firmware reports both.
        if (i.memArray.slots)
            kv("Populated slots",
               std::to_string(i.dimms.size()) + " of " + std::to_string(i.memArray.slots));
    }

    if (!i.memArray.location.empty() || i.memArray.slots) {
        sec("Memory array (SMBIOS type 16)");
        kv("Location", i.memArray.location.empty() ? "n/a" : i.memArray.location);
        kv("Use", i.memArray.use.empty() ? "n/a" : i.memArray.use);
        kv("Error correction", i.memArray.ecc.empty() ? "n/a" : i.memArray.ecc);
        kv("Max capacity", i.memArray.maxCapacityMB ? MBStr(i.memArray.maxCapacityMB) : "n/a");
        kv("Slots", i.memArray.slots ? std::to_string(i.memArray.slots) : "n/a");
    }

    sec("Modules (SMBIOS type 17)");
    if (i.dimms.empty()) {
        kv("Info", "no modules reported");
    } else {
        Block t{ 3, "", "", 0, {}, {}, {} };
        t.headers = { "Slot", "Size", "Type", "MT/s conf/max",
                      "Ranks", "Manufacturer", "Part number", "Serial" };
        for (const auto& d : i.dimms) {
            char sp[64];
            std::snprintf(sp, sizeof sp, "%u / %u", d.confMTs, d.maxMTs);
            std::string rk = d.ranks ? std::to_string(d.ranks) : "n/a";
            t.tableRows.push_back({
                d.locator.empty() ? d.bankLocator : d.locator,
                MBStr((unsigned long long)d.sizeMB),
                d.memType.empty() ? "n/a" : d.memType,
                sp,
                rk,
                d.manufacturer.empty() ? "n/a" : d.manufacturer,
                d.partNumber.empty() ? "n/a" : d.partNumber,
                d.serial.empty() ? "n/a" : d.serial,
            });
        }
        b.push_back(t);

        for (const auto& d : i.dimms) {
            char v[192];
            std::snprintf(v, sizeof v,
                "%s, %s, total %d / data %d bit, %u-%u mV (conf %u), set %u",
                d.typeDetail.empty() ? "-" : d.typeDetail.c_str(),
                d.formFactor.empty() ? "-" : d.formFactor.c_str(),
                d.totalWidthBits, d.dataWidthBits,
                d.minVoltageMv, d.maxVoltageMv, d.confVoltageMv,
                (unsigned)d.deviceSet);
            kv(d.locator.empty() ? d.bankLocator : d.locator, v);
        }
    }
    // Raw SPD data read over SMBus through the kernel driver.
    // Collected once at startup (see cpu_info.cpp, RefreshDynamic).
    sec("SPD (SMBus direct read)");
    {
        const auto& modules = CpuSpd();
        if (modules.empty()) {
            kv("Info", "not available (run as Administrator)");
        } else {
            Block t{ 3, "", "", 0, {}, {}, {} };
            t.headers = { "Module", "Type", "Size", "Timings", "Rated", "XMP", "Part number" };
            for (size_t n = 0; n < modules.size(); ++n) {
                const auto& s = modules[n];
                char cap[32], tm[48], rt[32];
                std::snprintf(cap, sizeof cap, "%u MB", s.capacityMb);
                std::snprintf(tm, sizeof tm, "CL %u-%u-%u-%u", s.cl, s.trcd, s.trp, s.tras);
                std::snprintf(rt, sizeof rt, "%u MT/s", s.ratedMts);
                const char* ty = s.type == 5 ? "DDR5" : s.type == 4 ? "DDR4"
                               : s.type == 3 ? "DDR3" : "n/a";
                t.tableRows.push_back({
                    "#" + std::to_string(n),
                    ty,
                    cap,
                    tm,
                    rt,
                    s.xmp ? "Yes" : "No",
                    s.partNumber[0] ? s.partNumber : "n/a",
                });
            }
            b.push_back(t);
        }
    }

    return b;
}

static std::vector<Block> BuildGraphics(const CpuInfo& i) {
    std::vector<Block> b;
    auto sec = [&](const std::string& t) { b.push_back(Block{ 0, t, "", 0, {}, {}, {} }); };
    auto kv  = [&](const std::string& k, const std::string& v) {
        b.push_back(Block{ 1, k, v, 0, {}, {}, {} });
    };

    if (i.gpus.empty()) {
        sec("Graphics");
        kv("Info", "no adapters found");
        return b;
    }
    for (size_t n = 0; n < i.gpus.size(); ++n) {
        sec("Adapter " + std::to_string(n + 1));
        kv("Name", i.gpus[n].name);
        kv("VRAM", i.gpus[n].vramMB ? MBStr(i.gpus[n].vramMB) : "n/a");
        kv("Driver version", i.gpus[n].driverVersion);
    }
    return b;
}

static std::vector<Block> BuildAbout(const CpuInfo&) {
    std::vector<Block> b;
    auto sec = [&](const std::string& t) { b.push_back(Block{ 0, t, "", 0, {}, {}, {} }); };
    auto kv  = [&](const std::string& k, const std::string& v) {
        b.push_back(Block{ 1, k, v, 0, {}, {}, {} });
    };

    sec("About");
    kv("Project", "CMI - CPUMoreInfo");
    kv("Version", "0.7.0");
    kv("Build", __DATE__ " " __TIME__);
    kv("Language", "C++23 / CMake / Ninja / raylib / x86-64 asm layer");
    kv("Resources", "resources.dll: fonts + WinRing0 driver files (RCDATA)");
    kv("Technique",
       "CPUID (asm), GetSystemFirmwareTable (RSMB), RelationCache topology, "
       "CallNtPowerInformation per-core, GetSystemTimes");
    return b;
}

static std::vector<Block> BuildTab(int tab, const CpuInfo& i) {
    switch (tab) {
    case 0: return BuildCpu(i);
    case 1: return BuildCaches(i);
    case 2: return BuildBoard(i);
    case 3: return BuildBios(i);
    case 4: return BuildMemory(i);
    case 5: return BuildGraphics(i);
    default: return BuildAbout(i);
    }
}

// ---------- Block rendering ----------

static float DrawBlocks(const std::vector<Block>& blocks, const Rectangle& panel, float scrollY) {
    const float pad = 16.0f;
    const float size = 16.0f;
    const float rowH = 26.0f;
    const float sectionH = 34.0f;
    const float right = panel.x + panel.width - pad;
    const float left = panel.x + pad;
    const float avail = right - left;

    float keyW = 0;
    for (const auto& bl : blocks)
        if (bl.kind == 1 || bl.kind == 2)
            keyW = std::max(keyW, TxtW(bl.key, size));
    keyW = std::clamp(keyW + 24.0f, 180.0f, 340.0f);
    const float valX = left + keyW;
    const float valW = right - valX;

    float y = panel.y + 12 - scrollY;

    for (const auto& bl : blocks) {
        if (bl.kind == 0) {
            // Section header with accent bar.
            DrawRectangle((int)left - 8, (int)y, (int)avail + 16, 24, COL_PANEL2);
            DrawRectangle((int)left - 8, (int)y, 4, 24, COL_NEON);
            TxtTitle(FitTitle(bl.key, 15, avail), left + 4, y + 4, 15, COL_NEON);
            y += sectionH;
        } else if (bl.kind == 1) {
            Txt(bl.key, left, y, size, COL_KEY);
            Txt(Fit(bl.val, size, valW), valX, y, size, COL_TEXT);
            y += rowH;
        } else if (bl.kind == 2) {
            Txt(bl.key, left, y, size, COL_KEY);
            char vb[32];
            std::snprintf(vb, sizeof vb, "%d %%", (int)bl.pct);
            Txt(vb, valX, y, size, COL_TEXT);
            float bx = valX + TxtW(vb, size) + 12;
            float bw = right - bx;
            if (bw > 0) {
                Rectangle r{ bx, y + 7, bw, 12 };
                DrawRectangleRec(r, Color{ 40, 40, 46, 255 });
                DrawRectangleRec(Rectangle{ r.x, r.y, r.width * (float)bl.pct / 100.0f,
                                            r.height }, COL_NEON);
                DrawRectangleLinesEx(r, 1, COL_BORDER);
            }
            y += rowH;
        } else { // table
            int n = (int)bl.headers.size();
            if (n == 0 || bl.tableRows.empty()) continue;

            std::vector<float> cw(n, 0);
            for (int c = 0; c < n; ++c)
                cw[c] = TxtW(bl.headers[c], size);
            for (const auto& row : bl.tableRows)
                for (int c = 0; c < n && c < (int)row.size(); ++c)
                    cw[c] = std::max(cw[c], TxtW(row[c], size));
            for (int c = 0; c < n; ++c) cw[c] += 20.0f;

            float total = 0;
            for (float w : cw) total += w;
            while (total > avail && total > 0) {
                int widest = 0;
                for (int c = 1; c < n; ++c) if (cw[c] > cw[widest]) widest = c;
                float step = std::min(10.0f, cw[widest] - 50.0f);
                if (step <= 0) break;
                cw[widest] -= step;
                total -= step;
            }

            float x = left;
            for (int c = 0; c < n; ++c) {
                Txt(Fit(bl.headers[c], size, cw[c]), x, y, size, COL_NEON);
                x += cw[c];
            }
            y += rowH;
            DrawLine((int)left, (int)y - 4, (int)right, (int)y - 4, COL_NEONDIM);

            for (size_t rI = 0; rI < bl.tableRows.size(); ++rI) {
                if (rI % 2 == 1)
                    DrawRectangle((int)left - 8, (int)y - 3, (int)avail + 16, (int)rowH,
                                  COL_ROWALT);
                float cx2 = left;
                for (int c = 0; c < n; ++c) {
                    const std::string& cell =
                        c < (int)bl.tableRows[rI].size() ? bl.tableRows[rI][c] : std::string();
                    Txt(Fit(cell, size, cw[c]), cx2, y, size, COL_TEXT);
                    cx2 += cw[c];
                }
                y += rowH;
            }
            y += 6;
        }
    }
    return (y - panel.y + 12);
}

int main() {
    CpuInfo info = CollectCpuInfo();

    InitWindow(960, 660, "CMI - CPUMoreInfo");
    SetTargetFPS(60);
    gUiFont = LoadUiFont();
    gTitleFont = LoadTitleFont();
    SetTextureFilter(gUiFont.texture, TEXTURE_FILTER_BILINEAR);
    SetTextureFilter(gTitleFont.texture, TEXTURE_FILTER_BILINEAR);

    const char* tabs[] = { "CPU", "Caches", "Mainboard", "BIOS", "Memory", "Graphics", "About" };
    const int tabCount = 7;
    const float tabW = 112.0f, tabH = 30.0f, tabY = 74.0f;
    int active = 0;
    float scroll[tabCount] = {};

    double lastRefresh = -1.0;

    // Fan animation state.
    float fanAngle = 0.0f;
    float rpmSmooth = 900.0f;
    const float VISUAL_SCALE = 0.10f;

    while (!WindowShouldClose()) {
        float dt = GetFrameTime();

        if (GetTime() - lastRefresh > 0.5) {
            info.RefreshDynamic();
            lastRefresh = GetTime();
        }

        float targetRpm = 800.0f + info.cpuUsage * 16.0f; // 800..2400 RPM
        rpmSmooth += (targetRpm - rpmSmooth) * std::min(1.0f, dt * 3.0f);
        fanAngle += rpmSmooth * 6.0f * VISUAL_SCALE * dt;
        if (fanAngle >= 360.0f) fanAngle -= 360.0f;

        BeginDrawing();
        ClearBackground(COL_BG);

        // Header
        DrawRectangle(0, 0, 960, 64, COL_HEADER);
        DrawLine(0, 64, 960, 64, COL_NEONDIM);

        TxtItalic("CMI", 16, 6, 34, COL_NEON);
        float logoW = TxtTitleW("CMI", 34) + 10.0f;
        float fanCx = 24.0f + logoW + 26.0f;
        DrawFan(fanCx, 26.0f, 20.0f, fanAngle,
                0.5f + 0.5f * (float)std::sin(GetTime() * 3.0));

        char rpmB[32];
        std::snprintf(rpmB, sizeof rpmB, "%.0f RPM", rpmSmooth);
        float rpmW = TxtW(rpmB, 10);
        Txt(rpmB, fanCx - rpmW / 2, 51, 10, COL_NEON);

        TxtTitle("CPUMoreInfo", fanCx + 34.0f, 13, 22, COL_TEXT);
        Txt(Fit(info.brand, 14, 960 - (int)(fanCx + 34.0f) - 180),
            fanCx + 34.0f, 40, 14, COL_MUT);

        // Tabs
        float tx = 12;
        Vector2 mp = GetMousePosition();
        for (int i = 0; i < tabCount; ++i) {
            Rectangle r{ tx, tabY, tabW, tabH };
            bool hover = CheckCollisionPointRec(mp, r);
            Color bg = (i == active) ? COL_NEON
                     : hover         ? Color{ 42, 42, 48, 255 }
                                     : COL_PANEL2;
            DrawRectangleRec(r, bg);
            float tw2 = TxtTitleW(tabs[i], 16);
            TxtTitle(tabs[i], r.x + (r.width - tw2) / 2, r.y + 7, 16,
                     i == active ? COL_BLACK : COL_TEXT);
            if (hover && IsMouseButtonPressed(MOUSE_LEFT_BUTTON)) {
                active = i;
                scroll[i] = 0;
            }
            tx += tabW + 6;
        }

        Rectangle panel{ 12, 114, 936, 530 };
        DrawRectangleRec(panel, COL_PANEL);

        if (CheckCollisionPointRec(mp, panel))
            scroll[active] -= GetMouseWheelMove() * 40.0f;

        auto blocks = BuildTab(active, info);

        BeginScissorMode((int)panel.x, (int)panel.y,
                         (int)panel.width, (int)panel.height);
        float contentH = DrawBlocks(blocks, panel, scroll[active]);
        EndScissorMode();

        float maxScroll = std::max(0.0f, contentH - (panel.height - 24));
        scroll[active] = std::clamp(scroll[active], 0.0f, maxScroll);

        DrawRectangleLinesEx(panel, 1, COL_BORDER);

        if (maxScroll > 0) {
            float trackY = panel.y + 4;
            float trackH = panel.height - 8;
            float sbH = std::max(30.0f, trackH * panel.height / contentH);
            float t = maxScroll > 0 ? scroll[active] / maxScroll : 0;
            Rectangle sb{ panel.x + panel.width - 9,
                          trackY + t * (trackH - sbH), 6, sbH };
            DrawRectangleRec(sb, Color{ 160, 175, 0, 255 });
        }

        EndDrawing();
    }
    CloseWindow();
    return 0;
}
