# CMI — CPU More Info

A lightweight Windows hardware information tool with a raylib-based GUI.
Shows detailed CPU, cache, memory, motherboard, GPU and firmware information,
plus per-core temperatures and raw SPD data read directly from RAM modules
through a kernel driver.

## Features

- **CPU identification** — vendor, brand string, family/model/stepping,
  physical/virtual address bits (CPUID, via custom `cpu_asm.S` helpers).
- **Instruction set support** — MMX through AVX-512, SSE4a, XOP and more.
- **Cache** — L1/L2/L3 sizes, line size, associativity (CPUID leaf 4) and
  which logical cores share each cache instance.
- **Topology** — sockets, physical cores, logical cores, hyper-threading.
- **Clocks** — current/max frequency per core (CallNtPowerInformation)
  and measured TSC frequency.
- **Live monitoring** — CPU usage %, RAM total/free, per-core clocks,
  refreshed in real time.
- **Temperatures** — per-core readings on Intel via MSR (IA32_THERM_STATUS
  + TjMax from MSR 0x1A2) and ACPI thermal zones via WMI.
- **Memory** — DIMM slots from SMBIOS (type, size, ranks, speeds, voltages,
  serial/part numbers) plus raw SPD decoding over SMBus for DDR3/DDR4:
  capacity, timings (CL / tRCD / tRP / tRAS), rated speed, XMP detection.
- **Motherboard / BIOS** — BIOS vendor, version, date, languages,
  system configuration options (SMBIOS types 0-4, 12, 13, 16, 17).
- **UEFI** — firmware type, Secure Boot status, boot order and boot
  entries read from NVRAM (requires administrator).
- **GPU** — adapter name, driver version and VRAM size from the registry.
- **Operating system** — Windows name, build and display version.

## Requirements

- Windows 10/11, x86-64, MSYS2/MinGW-w64 toolchain.
- [raylib](https://www.raylib.com/) (fetched automatically at first configure).
- Administrator privileges for MSR temperatures, SPD reads and UEFI boot
  entries — CMI uses the WinRing0 kernel driver (`WinRing0x64.dll` / `.sys`)
  which must be kept next to `cmi.exe`.

## Building

```sh
cmake -B build -G Ninja
cmake --build build
```

The binary is built fully statically (no libstdc++/libgcc/winpthread DLLs).
The application icon is embedded via `resources.rc` + `cmi.ico`.

## Third-party components

- [raylib](https://github.com/raysan5/raylib) — zlib license.
- WinRing0 — kernel driver for MSR / SMBus / PCI access, its own license.
- Fonts: Exo 2, Orbitron — SIL Open Font License.

## License

CMI is released under the MIT License — see [LICENSE](LICENSE).
