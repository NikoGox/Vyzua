#include "splash.h"

#include <algorithm>

#include "../render/viewer.h"

static const UINT kHoldMs = 1100, kFadeMs = 350;

static LRESULT CALLBACK proc(HWND h, UINT msg, WPARAM w, LPARAM l) {
    if (msg == WM_TIMER) {
        ULONGLONG t = GetTickCount64() - ULONGLONG(GetWindowLongPtrW(h, GWLP_USERDATA));
        if (t >= kHoldMs + kFadeMs) {
            DestroyWindow(h);
        } else if (t > kHoldMs) {
            BLENDFUNCTION b{AC_SRC_OVER, 0, BYTE(255 - (t - kHoldMs) * 255 / kFadeMs), AC_SRC_ALPHA};
            UpdateLayeredWindow(h, nullptr, nullptr, nullptr, nullptr, nullptr, 0, &b, ULW_ALPHA);
        }
        return 0;
    }
    return DefWindowProcW(h, msg, w, l);
}

void showSplash(HWND owner) {
    int px = MulDiv(340, int(GetDpiForWindow(owner)), 96);
    const vz::Bytes& img = vz::logoPixels(px);
    if (img.empty()) return;
    WNDCLASSEXW wc{sizeof wc};
    wc.lpfnWndProc = proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"VyzuaSplash";
    RegisterClassExW(&wc);
    RECT r;
    GetWindowRect(owner, &r);
    POINT at{(r.left + r.right - px) / 2, (r.top + r.bottom - px) / 2}, zero{};
    // Transparente al raton y sin foco: nunca estorba.
    HWND h = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, wc.lpszClassName, L"", WS_POPUP, at.x, at.y,
                             px, px, owner, nullptr, wc.hInstance, nullptr);
    if (!h) return;
    BITMAPINFO bi{};
    bi.bmiHeader = {sizeof(BITMAPINFOHEADER), px, -px, 1, 32, BI_RGB, 0, 0, 0, 0, 0};
    void* bits = nullptr;
    HDC dc = CreateCompatibleDC(nullptr);
    HBITMAP bmp = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (bmp) {
        memcpy(bits, img.data(), img.size());
        HGDIOBJ old = SelectObject(dc, bmp);
        SIZE size{px, px};
        BLENDFUNCTION b{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
        UpdateLayeredWindow(h, nullptr, &at, &size, dc, &zero, 0, &b, ULW_ALPHA);
        SelectObject(dc, old);
        DeleteObject(bmp);
    }
    DeleteDC(dc);
    SetWindowLongPtrW(h, GWLP_USERDATA, LONG_PTR(GetTickCount64()));
    ShowWindow(h, SW_SHOWNOACTIVATE);
    SetTimer(h, 1, 15, nullptr);
}
