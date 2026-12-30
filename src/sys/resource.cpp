#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "resource.h"

#include <string>
#include <vector>

namespace res {

static HMODULE gRes = nullptr;

static std::wstring ExeDir() {
    wchar_t buf[MAX_PATH];
    DWORD n = GetModuleFileNameW(nullptr, buf, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return {};
    std::wstring s(buf, n);
    size_t p = s.find_last_of(L"\\/");
    return p == std::wstring::npos ? L"" : s.substr(0, p);
}

bool LoadModule() {
    if (gRes) return true;
    std::wstring dir = ExeDir();
    if (dir.empty()) return false;
    gRes = LoadLibraryW((dir + L"\\resources.dll").c_str());
    return gRes != nullptr;
}

void* Module() { return gRes; }

std::vector<uint8_t> Data(int id) {
    if (!gRes) return {};
    HRSRC hr = FindResourceW(gRes, MAKEINTRESOURCEW(id), MAKEINTRESOURCEW(10));
    if (!hr) return {};
    HGLOBAL hg = LoadResource(gRes, hr);
    if (!hg) return {};
    DWORD sz = SizeofResource(gRes, hr);
    if (!sz) return {};
    const void* p = LockResource(hg);
    if (!p) return {};
    const uint8_t* b = static_cast<const uint8_t*>(p);
    return std::vector<uint8_t>(b, b + sz);
}

static std::wstring TempDir() {
    wchar_t t[MAX_PATH];
    DWORD n = GetTempPathW(MAX_PATH, t);
    if (n == 0 || n >= MAX_PATH) return {};
    std::wstring dir = std::wstring(t, n) + L"cmi_res";
    CreateDirectoryW(dir.c_str(), nullptr); // fails if exists - fine
    return dir;
}

std::wstring Extract(int id, const wchar_t* fileName) {
    std::vector<uint8_t> data = Data(id);
    if (data.empty()) return {};
    std::wstring dir = TempDir();
    if (dir.empty()) return {};
    std::wstring path = dir + L"\\" + fileName;
    HANDLE f = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr,
                           CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return {};
    DWORD written = 0;
    BOOL ok = WriteFile(f, data.data(), (DWORD)data.size(), &written, nullptr);
    CloseHandle(f);
    return (ok && written == data.size()) ? path : std::wstring{};
}

std::wstring WinRing0DllPath() { return Extract(IDR_WINRING0_DLL, L"WinRing0x64.dll"); }
std::wstring WinRing0SysPath() { return Extract(IDR_WINRING0_SYS, L"WinRing0x64.sys"); }

std::wstring EnsureWinRing0() {
    std::wstring dll = WinRing0DllPath();
    if (dll.empty()) return {};
    WinRing0SysPath(); // .sys нужен только для CreateService, но пусть лежит рядом
    size_t p = dll.find_last_of(L"\\/");
    return p == std::wstring::npos ? L"" : dll.substr(0, p);
}

} // namespace res
