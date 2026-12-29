# CMI — CPU More Info

A hardware info utility for Windows with a raylib-powered UI. Shows CPU details,
per-core MSR temperatures (Intel), ACPI thermal zones, and memory SPD data read
directly over SMBus — no bloated frameworks, just Win32, a tiny kernel driver
helper and OpenGL.

## Features

- CPU identification: vendor, brand string, core/thread layout, CPUID feature flags
- Per-core temperature via MSRs (Intel) plus ACPI thermal zones via WMI
- Memory SPD read over SMBus (module info straight from the EEPROM)
- Low-level CPU queries through a small hand-written assembly layer
- Lightweight raylib GUI with custom fonts (Exo 2, Orbitron)
- Fully static build — the exe carries no libstdc++/libgcc/winpthread dependencies

## Requirements

- Windows x64
- MSR temperatures and SMBus access require the bundled **WinRing0** kernel driver
  (`WinRing0x64.sys` / `WinRing0x64.dll`). Run the app **as administrator**,
  otherwise temperature and SPD readouts will be unavailable.

## Building

Builds with CMake + Ninja on MSYS2 (mingw64):

```bash
cmake -B build -G Ninja
cmake --build build
```

raylib is fetched and built statically via FetchContent on the first configure,
so an internet connection is needed once. The icon comes from `resources.rc`
(`cmi.ico` in the project root). The resulting binary is `build/cmi.exe`.

## Third-party components

- [raylib](https://github.com/raysan5/raylib) — zlib license
- [WinRing0](https://github.com/GhiotBWinRT/WinRing0) — kernel driver for MSR/SMBus access, its own license
- Fonts: Exo 2, Orbitron — SIL Open Font License

## License

This project is licensed under the [MIT License](LICENSE).
