#define _WIN32_WINNT 0x0601
#include "cmi_kernel.h"

KernelAccess gKernel;

// ---------- SMBus port I/O helpers (Intel PCH-compatible layout) ----------

struct SmbusRegs {
    enum : unsigned short { STS = 0, CNT = 2, CMD = 3, ADD = 4, DAT0 = 5, DAT1 = 6 };
};

static bool WaitIdle(unsigned short io) {
    for (int i = 0; i < 1000; ++i) {
        if (!(gKernel.ReadIoPortByte(io + SmbusRegs::STS) & 0x01)) return true;
        Sleep(1);
    }
    return false;
}

bool KernelAccess::SmBusWordRead(unsigned short io, unsigned char dev7,
                                 unsigned char cmd, unsigned short& val) {
    if (!ok) return false;
    if (!WaitIdle(io)) return false;
    WriteIoPortByte(io + SmbusRegs::CMD, cmd);
    WriteIoPortByte(io + SmbusRegs::ADD, (BYTE)((dev7 << 1) | 1));
    WriteIoPortByte(io + SmbusRegs::CNT, 0x43); // START | word read
    bool okDone = false;
    BYTE st = 0;
    for (int i = 0; i < 2000; ++i) {
        st = ReadIoPortByte(io + SmbusRegs::STS);
        if (st & 0x01) { okDone = true; break; }
        if (st & 0x1C) break;
        Sleep(1);
    }
    WriteIoPortByte(io + SmbusRegs::STS, st); // Clear status (W1C).
    if (!okDone) return false;
    BYTE d0 = ReadIoPortByte(io + SmbusRegs::DAT0);
    BYTE d1 = ReadIoPortByte(io + SmbusRegs::DAT1);
    val = (unsigned short)(d0 | (d1 << 8));
    return true;
}

bool KernelAccess::SmBusByteWrite(unsigned short io, unsigned char dev7,
                                  unsigned char cmd, unsigned char val) {
    if (!ok) return false;
    if (!WaitIdle(io)) return false;
    WriteIoPortByte(io + SmbusRegs::CMD, cmd);
    WriteIoPortByte(io + SmbusRegs::ADD, (BYTE)(dev7 << 1));
    WriteIoPortByte(io + SmbusRegs::DAT0, val);
    WriteIoPortByte(io + SmbusRegs::CNT, 0x42); // START | byte write
    bool okDone = false;
    BYTE st = 0;
    for (int i = 0; i < 2000; ++i) {
        st = ReadIoPortByte(io + SmbusRegs::STS);
        if (st & 0x01) { okDone = true; break; }
        if (st & 0x1C) break;
        Sleep(1);
    }
    WriteIoPortByte(io + SmbusRegs::STS, st);
    return okDone;
}
