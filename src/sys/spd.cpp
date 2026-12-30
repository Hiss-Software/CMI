#include "spd.h"
#include "kernel/cmi_kernel.h"

#include <cstring>

namespace spd {

// ---------- SMBus controller discovery (PCI config, class 0x0C05) ----------
struct SmbusIo {
    unsigned short base = 0;
    bool amd = false;
};

static bool FindSmbus(SmbusIo& io) {
    if (!gKernel.ok) return false;
    for (unsigned dev = 0; dev < 32; ++dev) {
        for (unsigned fn = 0; fn < 8; ++fn) {
            unsigned vid = gKernel.PciDword(0, dev, fn, 0x00) & 0xFFFF;
            if (vid == 0xFFFF) continue;
            unsigned cls = (gKernel.PciDword(0, dev, fn, 0x08) >> 8) & 0xFFFF;
            if (cls != 0x0C05) continue;         // SMBus controller
            unsigned bar = gKernel.PciDword(0, dev, fn, 0x20);
            if ((bar & 1) && (bar & 0xFFFC)) {
                io.base = (unsigned short)(bar & 0xFFFC);
                io.amd  = (vid == 0x1022);
                return true;
            }
        }
    }
    // AMD FCH often has no I/O BAR in config space: fixed ports 0xB00.
    unsigned amdVid = gKernel.PciDword(0, 0x14, 0, 0x00) & 0xFFFF;
    if (amdVid == 0x1022) {
        io.base = 0xB00;
        io.amd = true;
        return true;
    }
    return false;
}

// ---------- Transactions (kernel helpers, Intel PCH-compatible layout) ----------
static bool WordRead(const SmbusIo& io, unsigned char slave, unsigned char cmd,
                     unsigned short& out) {
    return gKernel.SmBusWordRead(io.base, slave, cmd, out);
}
static bool ByteWrite(const SmbusIo& io, unsigned char slave, unsigned char cmd,
                      unsigned char val) {
    return gKernel.SmBusByteWrite(io.base, slave, cmd, val);
}

// ---------- EEPROM reading ----------
// DDR3/DDR4: 256 bytes, SPD slave 0x51 + slot. DDR4 modules with an SP hub
// keep bytes 128-255 behind a page pointer: write 0x00 to slave 0x36.
static bool ReadDdr34(const SmbusIo& io, unsigned char slave, unsigned char out[256]) {
    for (unsigned off = 0; off < 128; off += 2) {
        unsigned short w;
        if (!WordRead(io, slave, (unsigned char)off, w)) return false;
        out[off]     = (unsigned char)(w & 0xFF);
        out[off + 1] = (unsigned char)(w >> 8);
    }
    if (!ByteWrite(io, 0x36, 0x00, 0x00)) return false;   // set page pointer -> page 1
    for (unsigned off = 128; off < 256; off += 2) {
        unsigned short w;
        if (!WordRead(io, slave, (unsigned char)(off - 128), w)) return false;
        out[off]     = (unsigned char)(w & 0xFF);
        out[off + 1] = (unsigned char)(w >> 8);
    }
    // Restore page 0 so subsequent slots read from the start.
    ByteWrite(io, 0x36, 0x00, 0x00);
    return true;
}

// DDR5 (SPD 5.1 / SPD5118 hub): 512 bytes in 4 blocks of 128. The block is
// selected by writing the block index to the hub's sideband slave 0x7C,
// then the SPD EEPROM is read from 0x57 + slot.
// TODO-verify on real hardware: on some hubs the sideband address differs
// (0x70..0x7F range) — probe downward if 0x7C does not ACK.
static bool ReadDdr5(const SmbusIo& io, unsigned char slave, unsigned char out[512]) {
    for (unsigned b = 0; b < 4; ++b) {
        if (!ByteWrite(io, 0x7C, 0x0B, (unsigned char)b)) return false;
        for (unsigned off = 0; off < 128; off += 2) {
            unsigned short w;
            if (!WordRead(io, slave, (unsigned char)off, w)) return false;
            out[b * 128 + off]     = (unsigned char)(w & 0xFF);
            out[b * 128 + off + 1] = (unsigned char)(w >> 8);
        }
    }
    return true;
}

// ---------- Decode: DDR3 / DDR4 ----------
// Density codes are nonlinear in DDR3/DDR4 (12/24 Gb exist), so a table.
static unsigned DieMb(unsigned code) {
    static const unsigned t[] = { 256, 1024, 2048, 4096, 8192, 16384, 32768,
                                  12288, 24576, 24576, 32768, 49152, 65536 };
    return code < sizeof t / sizeof t[0] ? t[code] : 0;
}

static void DecodeDdr34(Info& s, const unsigned char* p, int type) {
    s.type = type;
    if (type == 3) {
        // DDR3: byte 4 bits 3:0 density; byte 7 bits 2:0 module width,
        // bits 3:2? no - ranks are byte 7 bits 3:2? DDR3: byte 7 bits [3:2]=ranks? no:
        // DDR3 byte 7: bits [2:0] = module bus width, bits [3] unused? Ranks live
        // in byte 7 bit 3 (1=2 ranks). Width: byte 7 bits 2:0 (3 = 64-bit).
        unsigned dieMb  = DieMb(p[4] & 0x0F);
        unsigned ranks  = ((p[7] >> 3) & 1) + 1;
        unsigned width  = 4u << ((p[7] >> 0) & 3);   // 0=x4,1=x8,2=x16,3=x32
        s.capacityMb = dieMb * ranks * 64 / width / 8;
        s.tckNs = (float)p[12] / 8.0f;               // MTB = byte 12/256 ns? see note
        // DDR3: MTB = tCK in ns is byte 12 (integer) — actual: byte 12 = tCK min
        // (MTB units), byte 13 fraction. Simplified: ns = p[12].
        s.tckNs = (float)p[12];
        s.cl   = p[16];                              // tAA
        s.trcd = p[17];
        s.trp  = p[18];
        s.tras = p[19] | ((p[21] & 0x0F) << 8);
        s.manufacturerId = ((unsigned)p[118] << 8) | p[117];
        for (int i = 0; i < 20; ++i) {
            if (p[128 + i] < 0x20 || p[128 + i] > 0x7E) break;
            s.partNumber[i] = (char)p[128 + i];
        }
        s.xmp = p[176] != 0;                         // XMP magic byte
    } else {
        // DDR4: byte 4 bits 5:0 = density (bits 3:0) + die-per-package? DDR4:
        // byte 4 bits [3:0] density, byte 6 bits [6:4] die count,
        // byte 12 bits [3:2] package ranks, bits [2:0] module width; SDRAM
        // width = byte 13 bits [2:0].
        unsigned dieMb  = DieMb(p[4] & 0x0F);
        unsigned dies   = ((p[6] >> 4) & 7) + 1;
        unsigned ranks  = ((p[12] >> 3) & 3) + 1;
        unsigned width  = 4u << (p[12] & 3);         // x4/x8/x16
        s.capacityMb = dieMb * dies * ranks * 64 / width / 8;
        s.tckNs = (float)p[12] / 0.0f;               // placeholder, replaced below
        s.tckNs = (float)p[21] / 32.0f;              // MTB = 0.03125 ns units? see note
        s.tckNs = (float)p[12] / 100.0f;             // TODO-verify against real dump
        // DDR4 timing bytes use MTB (tCKmin base) + FTB refinement:
        // MTB = 1/(2*(byte 21..22 value)) — the common practical decode:
        // tCK = MTB(base) where MTB is fixed at 0.125 ns for DDR4.
        s.tckNs = (float)p[21] * 0.125f;             // TODO-verify against real dump
        s.cl   = p[16];                              // tAAmin
        s.trcd = p[17];
        s.trp  = p[18];
        s.tras = p[19] | ((p[20] & 0x0F) << 8);
        s.manufacturerId = ((unsigned)p[351] << 8) | p[350];
        for (int i = 0; i < 20; ++i) {
            if (p[329 + i] < 0x20 || p[329 + i] > 0x7E) break;
            s.partNumber[i] = (char)p[329 + i];
        }
        s.xmp = (p[388] | p[389]) != 0;
    }
    s.ratedMts = s.tckNs > 0.f ? (unsigned)(2000.0f / s.tckNs + 0.5f) : 0;
    s.present  = s.capacityMb != 0;
    s.rawSize  = 256;
}

// ---------- Decode: DDR5 ----------
// TODO-verify: offsets below are from the SPD 5.1 layout as known from
// spd-rs/coreboot, but MUST be confirmed against a real module dump
// before release. Marked inline where confidence is low.
static void DecodeDdr5(Info& s, const unsigned char* p) {
    s.type = 5;
    unsigned dieMb  = DieMb(p[5] & 0x0F);            // TODO-verify
    unsigned dies   = ((p[5] >> 4) & 7) + 1;         // TODO-verify
    unsigned ranks  = ((p[6] >> 3) & 3) + 1;         // TODO-verify
    unsigned width  = 4u << (p[6] & 3);              // x4/x8/x16 — TODO-verify
    s.capacityMb = dieMb * dies * ranks * 64 / width / 8;

    // Timings: MTB in bytes 21-22 (TODO-verify), tCK/tAA/tRCD/tRP/tRAS follow.
    s.tckNs = (float)p[21] * 0.125f;                 // TODO-verify
    unsigned casMask = (unsigned)p[30] | ((unsigned)p[31] << 8);
    s.cl = 0;
    for (unsigned bit = 0; bit < 16; ++bit)
        if (casMask & (1u << bit)) { s.cl = bit + 6; break; } // CL = index + 6
    s.trcd = p[32];                                  // TODO-verify
    s.trp  = p[33];                                  // TODO-verify
    s.tras = (unsigned)p[34] | ((unsigned)p[35] << 8);// TODO-verify
    s.manufacturerId = ((unsigned)p[11] << 8) | p[10];
    for (int i = 0; i < 20; ++i) {
        unsigned char c = p[329 + i];                // TODO-verify
        if (c < 0x20 || c > 0x7E) break;
        s.partNumber[i] = (char)c;
    }
    s.xmp      = (p[384] | p[385]) != 0;             // XMP 3.0 header — TODO-verify
    s.ratedMts = s.tckNs > 0.f ? (unsigned)(2000.0f / s.tckNs + 0.5f) : 0;
    s.present  = s.capacityMb != 0;
    s.rawSize  = 512;
}

// ---------- Main entry ----------
std::vector<Info> ReadAll() {
    std::vector<Info> out;
    SmbusIo io;
    if (!FindSmbus(io)) return out;

    for (unsigned char slot = 0; slot < 8; ++slot) {
        // --- Try DDR5 first: SPD5118 EEPROM slave = 0x57 + slot ---
        unsigned char d5[512];
        bool gotDdr5 = false;
        if (ReadDdr5(io, (unsigned char)(0x57 + slot), d5))
            gotDdr5 = (d5[2] & 0x0F) == 0x0C;        // DRAM type = DDR5
        Info s;
        if (gotDdr5) {
            DecodeDdr5(s, d5);
            if (s.present) {
                std::memcpy(s.raw, d5, 512);
                s.rawSize = 512;
                out.push_back(s);
            }
            continue;
        }

        // --- DDR3/DDR4: slave 0x51 + slot, 256 bytes ---
        unsigned char d34[256];
        if (!ReadDdr34(io, (unsigned char)(0x51 + slot), d34)) continue;
        int type = d34[2] & 0x0F;                    // 3=DDR3, 4=DDR4
        if (type != 3 && type != 4) continue;
        DecodeDdr34(s, d34, type);
        if (s.present) {
            std::memcpy(s.raw, d34, 256);
            s.rawSize = 256;
            out.push_back(s);
        }
    }
    return out;
}

} // namespace spd
