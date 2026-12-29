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

// Read 512 bytes of SPD data by selecting the page via SPA0 (dev 0x37, cmd 0x36).
static bool ReadSpd512(unsigned short io, unsigned char dev7,
                       unsigned char out[512]) {
    for (int page = 0; page < 2; ++page) {
        if (page) gKernel.SmBusByteWrite(io, 0x37, 0x36, 1); // Select page 1.
        for (int i = 0; i < 128; ++i) {
            unsigned short w;
            // Read one word at a time; SPD returns bytes i and i+1.
            if (!gKernel.SmBusWordRead(io, dev7, (unsigned char)i, w)) {
                if (page) gKernel.SmBusByteWrite(io, 0x37, 0x36, 0);
                return page == 0 ? false : true; // 256 bytes is enough for DDR3.
            }
            out[page * 256 + 2 * i]     = w & 0xFF;
            out[page * 256 + 2 * i + 1] = w >> 8;
        }
        if (page) gKernel.SmBusByteWrite(io, 0x37, 0x36, 0);
    }
    return true;
}

bool SpdScan(std::vector<SpdInfo>& out) {
    out.clear();
    if (!gKernel.ok) return false;

    unsigned short io = 0;
    if (!FindSmbusBase(io)) return false;

    for (unsigned char dev = 0x50; dev <= 0x57; ++dev) {
        unsigned char d[512]{};
        // Quick probe: byte 0 contains "bytes used".
        unsigned short w;
        if (!gKernel.SmBusWordRead(io, dev, 0, w)) continue;
        if ((w & 0xFF) == 0 || (w & 0xFF) > 0x80) continue; // Not SPD.

        if (!ReadSpd512(io, dev, d)) continue;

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
            s.type = "DDR5";
            // DDR5 SPD is 512 bytes; full decoding is not implemented here.
        } else {
            s.type = "unknown 0x" + std::to_string(type);
        }

        out.push_back(s);
    }
    return true;
}
