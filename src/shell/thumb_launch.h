// Dibuja una miniatura en un proceso aparte (Vyzua.exe --thumb): un archivo danado no afecta a quien la pide.
#pragma once
#include <windows.h>

#include <cstring>
#include <string>

#include "thumb_protocol.h"

inline bool compilerObject(const wchar_t* path) {
    // Evita lanzar un proceso por cada .obj de una carpeta de compilacion.
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return true;
    char b[256];
    DWORD n = 0;
    ReadFile(h, b, sizeof b, &n, nullptr);
    CloseHandle(h);
    return n == 0 || memchr(b, 0, n) != nullptr;
}

inline HBITMAP renderThumb(const wchar_t* exe, const std::wstring& path, int px) {
    SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
    size_t bytes = size_t(px) * px * 4;
    HANDLE map = CreateFileMappingW(INVALID_HANDLE_VALUE, &sa, PAGE_READWRITE, 0, DWORD(sizeof(ThumbHeader) + bytes), nullptr);
    if (!map) return nullptr;
    HBITMAP bmp = nullptr;
    // Solo se hereda este handle, no los del Explorador.
    SIZE_T size = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
    std::string buf(size, 0);
    STARTUPINFOEXW si{};
    si.StartupInfo.cb = sizeof si;
    si.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(buf.data());
    PROCESS_INFORMATION pi{};
    if (InitializeProcThreadAttributeList(si.lpAttributeList, 1, 0, &size)) {
        UpdateProcThreadAttribute(si.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, &map, sizeof map, nullptr, nullptr);
        std::wstring cmd = L"\"" + std::wstring(exe) + L"\" --thumb " + std::to_wstring(px) + L" " +
                           std::to_wstring(uint64_t(uintptr_t(map))) + L" \"" + path + L"\"";
        if (CreateProcessW(exe, cmd.data(), nullptr, nullptr, TRUE, EXTENDED_STARTUPINFO_PRESENT | CREATE_NO_WINDOW, nullptr, nullptr,
                           &si.StartupInfo, &pi)) {
            if (WaitForSingleObject(pi.hProcess, 30000) != WAIT_OBJECT_0) TerminateProcess(pi.hProcess, 9);
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
            if (void* v = MapViewOfFile(map, FILE_MAP_READ, 0, 0, 0)) {
                if (static_cast<ThumbHeader*>(v)->ready == kThumbReady) {
                    BITMAPINFO bi{};
                    bi.bmiHeader = {sizeof(BITMAPINFOHEADER), px, -px, 1, 32, BI_RGB, 0, 0, 0, 0, 0};
                    void* bits = nullptr;
                    bmp = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
                    if (bmp) memcpy(bits, static_cast<uint8_t*>(v) + sizeof(ThumbHeader), bytes);
                }
                UnmapViewOfFile(v);
            }
        }
        DeleteProcThreadAttributeList(si.lpAttributeList);
    }
    CloseHandle(map);
    return bmp;
}
