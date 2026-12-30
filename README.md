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
  refreshed every 0.5 s in real time.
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
- [raylib](https://www.raylib.com/) installed as a system package:

  ```sh
  pacman -S mingw-w64-x86_64-raylib
  ```

- Administrator privileges for MSR temperatures, SPD reads and UEFI boot
  entries. CMI uses the WinRing0 kernel driver (`WinRing0x64.dll` / `.sys`),
  which is bundled inside `resources.dll` and unpacked to `%TEMP%\\cmi_res`
  at first use — no driver files need to be kept next to the exe.

## Building

```sh
cmake -B build -G Ninja
cmake --build build
```

The build produces two binaries in the build directory:

- `cmi.exe` — the application (fully static: no libstdc++/libgcc/winpthread
  DLLs);
- `resources.dll` — a resource-only DLL with all bundled assets, copied next
  to `cmi.exe` automatically by the build.

`libraylib.dll` and `glfw3.dll` are copied next to the exe by a POST_BUILD
step, so the binary runs straight from the build directory.

The application icon is embedded via `resources.rc` + `cmi.ico`.

## Running

- `cmi.exe` looks for `resources.dll` in its own directory. Without it the
  program still runs, but fonts fall back to system fonts (Segoe UI -> Arial
  -> Consola) and the bundled WinRing0 copy is unavailable — in that case
  `WinRing0x64.dll`/`.sys` are searched next to the exe and in PATH
  (convenient for development).
- Run as administrator to enable MSR temperatures, SPD reads and UEFI boot
  entries. Without elevation those sections are empty or show a hint; the
  kernel wrapper reports `InitializeOls` failure with a suggestion to run
  elevated.

## User interface

A 960x660 raylib window with seven tabs:

- **CPU** — brand string, vendor, family/model/stepping, topology, clocks,
  instruction sets, live usage and per-core temperature readings.
- **Caches** — L1I/L1D/L2/L3 per instance: size, line size, associativity,
  which logical cores share each instance.
- **Mainboard** — motherboard vendor, model, chipset info (SMBIOS).
- **BIOS** — BIOS vendor, version, date, languages, config options; UEFI
  firmware type, Secure Boot state, boot order and NVRAM boot entries.
- **Memory** — SMBIOS DIMM slots (type, size, ranks, speeds, voltages,
  serial/part numbers) and decoded SPD data: capacity, CL/tRCD/tRP/tRAS,
  rated speed, XMP detection.
- **Graphics** — adapter name, driver version, VRAM size.
- **About** — program info and licenses.

A fan animation in the header spins at a speed tied to current CPU load
(800-2400 RPM). The active tab is scrolled with the mouse wheel; a scrollbar
appears when content exceeds the viewport.

## Bundled resources

`resources.dll` (built from `src/sys/resources_dll.cpp` +
`src/sys/resources_dll.rc`) embeds the following RCDATA blobs:

| Resource ID          | Name                        | Purpose                    |
|----------------------|-----------------------------|----------------------------|
| `IDR_WINRING0_DLL`   | `WinRing0x64.dll`           | driver access DLL          |
| `IDR_WINRING0_SYS`   | `WinRing0x64.sys`           | kernel driver              |
| `IDR_FONT_ORBITRON`  | `Orbitron-VariableFont.ttf` | section headers / title    |
| `IDR_FONT_EXO2`      | `Exo2-VariableFont.ttf`     | all other UI text          |

IDs live in `src/sys/resource.h` (also included by the `.rc` — its C++ part
is guarded by `#ifndef RC_INVOKED`, because windres preprocesses the `.rc`
with a resource-only preprocessor that has no C++ standard library).

At runtime `res::Extract` writes the WinRing0 files to `%TEMP%\\cmi_res` and
`res::EnsureWinRing0` returns the directory for the kernel wrapper. Fonts are
loaded straight from memory via `LoadFontFromMemory` — nothing is written to
disk for them.

The `.rc` file declares `OBJECT_DEPENDS` on the font and driver files, so
changing any of them triggers a rebuild of `resources.dll`.

## Architecture / source layout

| File                          | Purpose                                                        |
|-------------------------------|----------------------------------------------------------------|
| `src/main.cpp`                | raylib UI: window, tabs, fan animation, scrolling               |
| `src/sys/cpu_info.cpp/.h`     | CPUID decoding, topology, caches, instruction sets              |
| `src/sys/temp.cpp`            | MSR per-core temperatures (Intel) + ACPI zones via WMI          |
| `src/sys/spd.cpp`             | SPD read over SMBus and DDR3/DDR4 decode                        |
| `src/sys/kernel/cmi_kernel.cpp/.h` | WinRing0 wrapper: MSR, PCI config, port I/O for SMBus      |
| `src/asm/cpu_asm.S`           | raw CPUID / RDTSC helpers                                       |
| `src/sys/resource.cpp`        | loads `resources.dll`, extracts RCDATA blobs                    |
| `src/sys/resources_dll.cpp`   | the resource DLL itself (no logic, just image + resources)      |

## Third-party components

- [raylib](https://github.com/raysan5/raylib) — zlib license.
- WinRing0 — kernel driver for MSR / SMBus / PCI access, its own license.
- Fonts: Exo 2, Orbitron — SIL Open Font License.

## License

CMI is released under the MIT License — see [LICENSE](LICENSE).
