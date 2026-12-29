#pragma once
#include <string>
#include <vector>

struct ThermalZone {
    std::string name;
    double celsius = 0.0;
};

bool TempInit();
std::vector<ThermalZone> TempRead();
