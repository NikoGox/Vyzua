// Prueba la extension sin instalarla, llamando a la DLL igual que lo hace el Explorador.
//   shelltest thumb   <dll> <modelo> <salida.png> <px>
//   shelltest drag    -     <modelo> - -
//   shelltest preview <dll> <modelo> <salida.png> <segundos>
#include <windows.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <thumbcache.h>

#include <cstdio>

#include "../src/render/viewer.h"
#include "../src/shell/ids.h"

using Microsoft::WRL::ComPtr;

static int fail(const char* what, HRESULT hr) {
    printf("FALLO %s: 0x%08lX\n", what, hr);
    return 1;
}
static bool bitmapToPng(HBITMAP b, const wchar_t* out, bool opaque) {
    BITMAP bm;
    GetObjectW(b, sizeof bm, &bm);
    BITMAPINFO bi{};
    bi.bmiHeader = {sizeof(BITMAPINFOHEADER), bm.bmWidth, -bm.bmHeight, 1, 32, BI_RGB, 0, 0, 0, 0, 0};
    vz::Bytes px(size_t(bm.bmWidth) * bm.bmHeight * 4);
    HDC dc = GetDC(nullptr);
    GetDIBits(dc, b, 0, UINT(bm.bmHeight), px.data(), &bi, DIB_RGB_COLORS);
    ReleaseDC(nullptr, dc);
    if (opaque)
        for (size_t i = 3; i < px.size(); i += 4) px[i] = 255;
    return vz::savePng(out, bm.bmWidth, bm.bmHeight, px);
}

int wmain(int argc, wchar_t** a) {
    if (argc < 6) return 2;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (!wcscmp(a[1], L"drag")) {  // lo que recibe el programa donde se suelta el archivo
        ComPtr<IDataObject> d;
        HRESULT h = vz::fileDataObject(a[3], &d);
        FORMATETC fe{CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
        STGMEDIUM sm{};
        if (FAILED(h) || FAILED(h = d->GetData(&fe, &sm))) return fail("arrastre", h);
        wchar_t p[4096] = L"";
        UINT n = DragQueryFileW(HDROP(sm.hGlobal), ~0u, nullptr, 0);
        DragQueryFileW(HDROP(sm.hGlobal), 0, p, 4096);
        printf("arrastre: %u archivo(s): %ls\n", n, p);
        return n == 1 && !_wcsicmp(p, a[3]) ? 0 : 1;
    }
    HMODULE dll = LoadLibraryW(a[2]);
    auto get = reinterpret_cast<HRESULT(STDAPICALLTYPE*)(REFCLSID, REFIID, void**)>(dll ? GetProcAddress(dll, "DllGetClassObject") : nullptr);
    if (!get) return fail("DllGetClassObject", HRESULT_FROM_WIN32(GetLastError()));
    bool thumb = !wcscmp(a[1], L"thumb");
    ComPtr<IClassFactory> f;
    ComPtr<IInitializeWithFile> init;
    HRESULT hr = get(thumb ? CLSID_VyzuaThumb : CLSID_VyzuaPreview, IID_PPV_ARGS(&f));
    if (FAILED(hr) || FAILED(hr = f->CreateInstance(nullptr, IID_PPV_ARGS(&init))) || FAILED(hr = init->Initialize(a[3], STGM_READ))) return fail("init", hr);
    if (thumb) {
        ComPtr<IThumbnailProvider> t;
        init.As(&t);
        HBITMAP b = nullptr;
        WTS_ALPHATYPE at;
        ULONGLONG t0 = GetTickCount64();
        if (FAILED(hr = t->GetThumbnail(UINT(_wtoi(a[5])), &b, &at))) return fail("GetThumbnail", hr);
        printf("miniatura en %llu ms\n", GetTickCount64() - t0);
        return bitmapToPng(b, a[4], false) ? 0 : 1;
    }
    HWND w = CreateWindowExW(WS_EX_TOOLWINDOW, L"STATIC", L"prueba", WS_POPUP | WS_VISIBLE, 60, 60, 460, 560, nullptr, nullptr, nullptr, nullptr);
    ComPtr<IPreviewHandler> p;
    init.As(&p);
    RECT rc{0, 0, 460, 560};
    p->SetWindow(w, &rc);
    if (FAILED(hr = p->DoPreview())) return fail("DoPreview", hr);
    MSG m;
    for (ULONGLONG end = GetTickCount64() + ULONGLONG(_wtoi(a[5])) * 1000; GetTickCount64() < end; Sleep(5))
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) TranslateMessage(&m), DispatchMessageW(&m);
    HDC sc = GetDC(nullptr), dc = CreateCompatibleDC(sc);
    HBITMAP b = CreateCompatibleBitmap(sc, 460, 560);
    HGDIOBJ old = SelectObject(dc, b);
    PrintWindow(w, dc, 2 /* PW_RENDERFULLCONTENT */);
    SelectObject(dc, old);
    bool ok = bitmapToPng(b, a[4], true);
    p->Unload();
    p.Reset(), init.Reset(), f.Reset();
    auto can = reinterpret_cast<HRESULT(STDAPICALLTYPE*)()>(GetProcAddress(dll, "DllCanUnloadNow"));
    printf("vista previa ok, se puede descargar: %s\n", can() == S_OK ? "si" : "NO");
    return ok ? 0 : 1;
}
