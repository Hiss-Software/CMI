#pragma once

// ---------- Resource IDs (used by resources_dll.rc) ----------
#define IDR_WINRING0_DLL  101
#define IDR_WINRING0_SYS  102
#define IDR_FONT_ORBITRON 103
#define IDR_FONT_EXO2     104

// The rest is C++-only: windres preprocessor includes this header for the
// .rc file and has no C++ standard library, so guard everything below.
#ifndef RC_INVOKED

#include <string>
#include <vector>
#include <cstdint>

namespace res {

// Loads resources.dll from the exe directory. Idempotent.
bool LoadModule();
void* Module();                 // HMODULE, nullptr if not loaded

// Raw blob of an RCDATA resource. Empty on failure.
std::vector<uint8_t> Data(int id);

// Writes an RCDATA resource to %TEMP%\cmi_res\<fileName>.
// Returns the full path, empty on failure.
std::wstring Extract(int id, const wchar_t* fileName);

// WinRing0 helpers: extracts dll+sys to the temp dir and returns
// the directory containing them (empty on failure).
std::wstring EnsureWinRing0();
std::wstring WinRing0DllPath();
std::wstring WinRing0SysPath();

} // namespace res

#endif // RC_INVOKED
