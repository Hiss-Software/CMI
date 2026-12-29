#define _WIN32_WINNT 0x0601
#include "kernel/cmi_kernel.h"
#include "spd.h"

#include <cstdio>
#include <string>
#include <vector>

// Find the SMBus controller by PCI class 0x0C05.
// I/O BAR offset: 0x20 (Intel PCH) or 0x60 (AMD FCH).
static bool FindSmbusBase(unsigned short& ioOut) {
    for (unsigned bus = 0; bus < 4; ++bus)
    for (unsigned dev = 0; dev < 32; ++dev)
    for (unsigned fn = 0; fn < 8; ++fn) {
        unsigned long cls = gKernel.PciDword(bus, dev, fn, 0x08);
        if ((cls >> 8) != 0x0C05) continue;
        for (unsigned off : { 0x20u, 0x60u }) {
            unsigned long bar = gKernel.PciDword(bus, dev, fn, off);
            if ((bar & 1) && (bar & 0xFFFC)) { ioOut = bar & 0xFFFC; return true; }
        }
        return false;
    }
    return false;
}

// Read 1024 bytes of SPD data by selecting pages via SPA0/SPA1.
// Page select register 0x36 covers bytes 0-511, 0x37 covers bytes 512-1023.
// 640 bytes is the JEDEC standard area; 0x280+ holds XMP 3.0, 0x340+ EXPO.
static bool ReadSpd(unsigned short io, unsigned char dev7,
                    unsigned char out[1024]) {
    for (int page = 0; page < 4; ++page) {
        // Switch page: reg 0x36 selects pages 0/1, reg 0x37 selects pages 2/3.
        unsigned char reg = page < 2 ? 0x36 : 0x37;
        unsigned char val = page & 1;
        if (page) gKernel.SmBusByteWrite(io, 0x37, reg, val);
        for (int i = 0; i < 128; ++i) {
            unsigned short w;
            // Read one word at a time; SPD returns bytes i and i+1.
            if (!gKernel.SmBusWordRead(io, dev7, (unsigned char)i, w)) {
                if (page) gKernel.SmBusByteWrite(io, 0x37, page < 2 ? 0x36 : 0x37, page & 1);
                // 256 bytes is enough for DDR3; 640 for DDR5 base config.
                if (page * 256 >= 256) return true;
                return false;
            }
            out[page * 256 + 2 * i]     = w & 0xFF;
            out[page * 256 + 2 * i + 1] = w >> 8;
        }
        if (page) gKernel.SmBusByteWrite(io, 0x37, reg, val);
    }
    return true;
}

// DDR5 die capacity per SPD byte 4 bits 6:3 (0 = invalid). Values in Gb.
static unsigned Ddr5DieGb(unsigned v) {
    static const unsigned map[] = { 0, 4, 8, 12, 16, 24, 32, 48, 64 };
    return v < 9 ? map[v] : 0;
}

// Decode the JEDEC standard area of a DDR5 SPD (bytes 0-639).
static void DecodeDdr5(SpdInfo& s, const unsigned char* d) {
    s.type = "DDR5";

    // Byte 4: bits 6:3 die capacity, bits 2:0 package ranks per PPKG.
    unsigned dieGb = Ddr5DieGb((d[4] >> 3) & 0xF);
    unsigned ranks = (d[4] & 0x7) == 0 ? 1 : (d[4] & 0x7); // 0=1, 1=2, 2=2(2x8)
    s.ranks = ranks;

    // Byte 6: SDRAM IO width (0=x4, 1=x8, 2=x16); chips per rank = 64 / width.
    static const unsigned ioWidth[] = { 4, 8, 16, 32 };
    unsigned w = ioWidth[d[6] & 0x3];
    unsigned chipsPerRank = 64 / w;

    // Capacity: die capacity * chips per rank * ranks (+ second package set if present).
    unsigned long long mb = (unsigned long long)dieGb * 128 * chipsPerRank * ranks;
    unsigned die2Gb = Ddr5DieGb((d[8] >> 3) & 0xF);
    unsigned ranks2 = (d[8] & 0x7) == 0 ? 1 : (d[8] & 0x7);
    unsigned w2 = ioWidth[d[10] & 0x3];
    if (die2Gb && d[8] != d[4])   // asymmetric: second package set present
        mb += (unsigned long long)die2Gb * 128 * (64 / w2) * ranks2;
    s.sizeMB = (unsigned)(mb / (1024 * 1024 / 1)); // Gb -> MB via *128

    // Bytes 16-18: VDD, VDDQ, VPP. 0x00 = standard 1.1 V; else ~10 mV steps.
    s.voltageMv = d[16] == 0 ? 1100 : 1100 + d[16] * 10;

    // Bytes 20-21: tCKAVGmin in MTC units (1 ps). MT/s = 2e6 / tCK_ps.
    unsigned tckPs = (unsigned)d[20] | ((unsigned)d[21] << 8);
    s.speedMTs = tckPs ? (unsigned)(2000000 / tckPs) : 0;

    // Bytes 24-28: CAS latency bitmap, 40 bits; bit n = CL (n + 22).
    unsigned long long cas = 0;
    for (int i = 0; i < 5; ++i) cas |= (unsigned long long)d[24 + i] << (8 * i);
    s.jedecCL = 0;
    for (int n = 0; n < 40; ++n)
        if (cas & (1ull << n)) { s.jedecCL = (unsigned)(n + 22); break; }

    // Timings are in ps; convert to clocks by dividing by tCK, rounding nearest.
    auto toCl = [&](unsigned ps) -> unsigned {
        return tckPs ? (unsigned)((ps + tckPs / 2) / tckPs) : 0;
    };
    s.tCL  = toCl((unsigned)d[30] | ((unsigned)d[31] << 8));  // tAA
    s.tRCD = toCl((unsigned)d[32] | ((unsigned)d[33] << 8));
    s.tRP  = toCl((unsigned)d[34] | ((unsigned)d[35] << 8));
    s.tRAS = toCl((unsigned)d[36] | ((unsigned)d[37] << 8));

    // XMP 3.0 header at 0x280, EXPO header at 0x340 (both beyond 512 bytes,
    // hence the full 1024-byte read). Magic varies between builds; accept
    // the two known spellings for XMP, exact "EXPO" for AMD.
    if ((d[0x280] == 'X' && d[0x281] == 'M') ||
        (d[0x280] == 'M' && d[0x281] == 'P'))
        s.xmp = true;
    if (d[0x340] == 'E' && d[0x341] == 'X' && d[0x342] == 'P' && d[0x343] == 'O')
        s.xmp = true;
}

bool SpdScan(std::vector<SpdInfo>& out) {
    out.clear();
    if (!gKernel.ok) return false;

    unsigned short io = 0;
    if (!FindSmbusBase(io)) return false;

    for (unsigned char dev = 0x50; dev <= 0x57; ++dev) {
        unsigned char d[1024]{};
        // Quick probe: byte 0 contains "bytes used".
        unsigned short w;
        if (!gKernel.SmBusWordRead(io, dev, 0, w)) continue;
        if ((w & 0xFF) == 0 || (w & 0xFF) > 0x80) continue; // Not SPD.

        if (!ReadSpd(io, dev, d)) continue;

        SpdInfo s;
        s.i2cAddr = dev;

        unsigned type = d[2];
        if (type == 0x0C) {
            s.type = "DDR4";
            unsigned banks = 4u << ((d[4] >> 4) & 0x3);   // 4/8 banks
            unsigned rows = 1u << (12 + (d[5] & 0x7));
            unsigned cols = 1u << (9 + ((d[5] >> 3) & 0x7));
            unsigned bytePerRow = rows * cols * banks;    // x4/x8/x16
            unsigned width = 4u << (d[8] & 0x7);          // bit width
            unsigned ranks = 1u + ((d[7] >> 3) & 0x7);
            s.ranks = ranks;
            s.sizeMB = (unsigned)(bytePerRow * ranks * (width / 8) / (1024 * 1024));
            unsigned volt = (d[6] >> 0) & 0x7;
            s.voltageMv = volt == 0 ? 1200 : (volt & 1 ? 1350 : 1500);
            // Timing: MTB = 125 ps (bit0 of byte9), tCK = byte12.
            unsigned mtb = (d[9] & 1) ? 50 : 125;
            unsigned tck = d[12] * mtb;
            s.speedMTs = tck ? (unsigned)(1000000 / tck) : 0;
            s.tCL  = d[24];
            s.tRCD = d[25];
            s.tRP  = d[26];
            s.tRAS = ((d[27] & 0x3F) << 8) | d[28];
            // CAS latencies: bytes 20-22.
            unsigned cas = (unsigned)d[20] | ((unsigned)d[21] << 8)
                         | ((unsigned)d[22] << 16);
            for (int b = 2; b < 24; ++b)
                if (cas & (1u << b)) s.jedecCL = (unsigned)(7 + b - 2);
            // XMP2 signature at 0x180.
            if (d[0x180] == 'S' && d[0x181] == 'P' && d[0x182] == 'I'
                && d[0x183] == 4)
                s.xmp = true;
        } else if (type == 0x0B) {
            s.type = "DDR3";
            unsigned width = 4u << (d[8] & 0x7);
            unsigned ranks = 1u + ((d[7] >> 3) & 0x7);
            s.ranks = ranks;
            unsigned cap = 256u << (d[4] & 0xF);   // 256 MB steps
            s.sizeMB = cap * ranks * (width / 64);
            unsigned mtb = 125;                    // DDR3 MTB = 125 ps
            s.speedMTs = d[9] ? (unsigned)(8000 / d[9]) : 0;
            s.tCL  = d[12];
            s.tRCD = d[13];
            s.tRP  = d[14];
            s.tRAS = ((d[15] & 0x3F) << 8) | d[16];
            // XMP signature at 0xB0 ("XMP").
            if (d[0xB0] == 'X' && d[0xB1] == 'M' && d[0xB2] == 'P')
                s.xmp = true;
        } else if (type == 0x12) {
            DecodeDdr5(s, d);
        } else {
            s.type = "unknown 0x" + std::to_string(type);
        }

        out.push_back(s);
    }
    return true;
}
