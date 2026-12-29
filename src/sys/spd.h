#pragma once
#include <string>
#include <vector>

struct SpdInfo {
    unsigned char i2cAddr = 0;
    std::string type;      // DDR4 / DDR3 / DDR5
    unsigned sizeMB = 0;
    unsigned speedMTs = 0;
    unsigned tCL = 0, tRCD = 0, tRP = 0, tRAS = 0;
    unsigned jedecCL = 0;
    unsigned ranks = 0;
    unsigned voltageMv = 0;
    bool xmp = false;
};

bool SpdScan(std::vector<SpdInfo>& out);
