#pragma once
#include <string>
#include <vector>

namespace spd {

struct Info {
    bool     present = false;
    bool     xmp = false;
    int      type = 0;              // 3=DDR3, 4=DDR4, 5=DDR5; 0 = unrecognized
    unsigned capacityMb = 0;
    unsigned ratedMts = 0;          // rated speed, MT/s
    unsigned cl = 0, trcd = 0, trp = 0, tras = 0; // in clock cycles
    float    tckNs = 0.f;           // tCKmin, ns
    char     partNumber[24] = {};
    unsigned manufacturerId = 0;    // JEP106: bank << 8 | id
    unsigned char raw[512] = {};    // raw dump (debug / verification)
    unsigned rawSize = 0;
};

// Reads all SPD slots through SMBus. Empty result = no SMBus controller found.
std::vector<Info> ReadAll();

} // namespace spd
