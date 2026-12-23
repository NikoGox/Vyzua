// VyzuaShell.dll - miniaturas y panel de vista previa del Explorador de Windows.
//
// Miniaturas: la DLL se carga dentro de explorer.exe, asi que NO lee modelos aqui. Lanza
// Vyzua.exe --thumb y recoge los pixeles; un archivo danado nunca puede tumbar el Explorador.
// Vista previa: Windows la ejecuta en prevhost.exe (proceso aislado), con el visor completo.
#include <windows.h>
#include <shlwapi.h>
#include <shobjidl.h>
#include <thumbcache.h>

#include <algorithm>
#include <atomic>
#include <new>
#include <string>

#include "../render/viewer.h"
#include "ids.h"
#include "thumb_protocol.h"

static HMODULE g_module;
static std::atomic<long> g_refs{0};

template <class... I>
struct Object : I... {
    std::atomic<ULONG> refs{1};
    Object() { ++g_refs; }
    virtual ~Object() { --g_refs; }
    IFACEMETHODIMP_(ULONG) AddRef() override { return ++refs; }
    IFACEMETHODIMP_(ULONG) Release() override {
        ULONG r = --refs;
        if (!r) delete this;
        return r;
    }
};

// ---------------------------------------------------------------- miniaturas

static bool compilerObject(const wchar_t* path) {
    // Evita lanzar un proceso por cada .obj de una carpeta de compilacion.
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return true;
    char b[256];
    DWORD n = 0;
    ReadFile(h, b, sizeof b, &n, nullptr);
    CloseHandle(h);
    return n == 0 || memchr(b, 0, n) != nullptr;
}

static HBITMAP renderThumb(const std::wstring& path, int px) {
    wchar_t exe[MAX_PATH];
    DWORD n = GetModuleFileNameW(g_module, exe, MAX_PATH);
    if (!n || n >= MAX_PATH - 12) return nullptr;
    PathRemoveFileSpecW(exe);
    PathAppendW(exe, L"Vyzua.exe");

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

struct Thumb : Object<IInitializeWithFile, IThumbnailProvider> {
    std::wstring path;
    IFACEMETHODIMP QueryInterface(REFIID id, void** out) override {
        static const QITAB t[] = {QITABENT(Thumb, IInitializeWithFile), QITABENT(Thumb, IThumbnailProvider), {}};
        return QISearch(this, t, id, out);
    }
    IFACEMETHODIMP Initialize(LPCWSTR p, DWORD) override {
        if (!path.empty()) return HRESULT_FROM_WIN32(ERROR_ALREADY_INITIALIZED);
        try {
            path = p;
        } catch (...) {
            return E_OUTOFMEMORY;
        }
        return S_OK;
    }
    IFACEMETHODIMP GetThumbnail(UINT cx, HBITMAP* bmp, WTS_ALPHATYPE* alpha) override {
        if (!bmp || !alpha) return E_POINTER;
        *bmp = nullptr;
        *alpha = WTSAT_ARGB;
        try {
            const wchar_t* e = PathFindExtensionW(path.c_str());
            if (!_wcsicmp(e, L".obj") && compilerObject(path.c_str())) return E_FAIL;
            *bmp = renderThumb(path, int(std::clamp(cx, 32u, 1024u)));
        } catch (...) {
        }
        return *bmp ? S_OK : E_FAIL;
    }
};

// ---------------------------------------------------------------- vista previa

struct Preview : Object<IInitializeWithFile, IPreviewHandler, IPreviewHandlerVisuals, IOleWindow, IObjectWithSite> {
    std::wstring path;
    HWND parent = nullptr, view = nullptr;
    RECT rc{};
    IUnknown* site = nullptr;
    IPreviewHandlerFrame* frame = nullptr;

    ~Preview() override {
        Unload();
        SetSite(nullptr);
    }
    IFACEMETHODIMP QueryInterface(REFIID id, void** out) override {
        static const QITAB t[] = {QITABENT(Preview, IInitializeWithFile), QITABENT(Preview, IPreviewHandler),
                                  QITABENT(Preview, IPreviewHandlerVisuals), QITABENT(Preview, IOleWindow),
                                  QITABENT(Preview, IObjectWithSite), {}};
        return QISearch(this, t, id, out);
    }
    IFACEMETHODIMP Initialize(LPCWSTR p, DWORD) override {
        try {
            path = p;
        } catch (...) {
            return E_OUTOFMEMORY;
        }
        return S_OK;
    }
    void place() {
        if (view) SetWindowPos(view, nullptr, rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top, SWP_NOZORDER | SWP_NOACTIVATE);
    }
    IFACEMETHODIMP SetWindow(HWND h, const RECT* r) override {
        if (!h || !r) return S_OK;
        parent = h, rc = *r;
        if (view) SetParent(view, parent), place();
        return S_OK;
    }
    IFACEMETHODIMP SetRect(const RECT* r) override {
        if (!r) return E_INVALIDARG;
        rc = *r;
        place();
        return S_OK;
    }
    IFACEMETHODIMP DoPreview() override {
        if (view || !parent || path.empty()) return E_FAIL;
        try {
            vz::Viewer* v = vz::Viewer::create(parent, rc, true);
            if (!v) return E_FAIL;
            view = v->hwnd();
            v->open(path);
        } catch (...) {
            return E_FAIL;
        }
        return S_OK;
    }
    IFACEMETHODIMP Unload() override {
        if (view) DestroyWindow(view), view = nullptr;
        path.clear();
        return S_OK;
    }
    IFACEMETHODIMP SetFocus() override {
        if (!view) return S_FALSE;
        ::SetFocus(view);
        return S_OK;
    }
    IFACEMETHODIMP QueryFocus(HWND* h) override {
        if (!h) return E_INVALIDARG;
        *h = ::GetFocus();
        return *h ? S_OK : HRESULT_FROM_WIN32(GetLastError());
    }
    IFACEMETHODIMP TranslateAccelerator(MSG* m) override { return frame ? frame->TranslateAccelerator(m) : S_FALSE; }
    IFACEMETHODIMP SetBackgroundColor(COLORREF) override { return S_OK; }
    IFACEMETHODIMP SetFont(const LOGFONTW*) override { return S_OK; }
    IFACEMETHODIMP SetTextColor(COLORREF) override { return S_OK; }
    IFACEMETHODIMP GetWindow(HWND* h) override {
        if (!h) return E_INVALIDARG;
        *h = view ? view : parent;
        return S_OK;
    }
    IFACEMETHODIMP ContextSensitiveHelp(BOOL) override { return E_NOTIMPL; }
    IFACEMETHODIMP SetSite(IUnknown* s) override {
        if (frame) frame->Release(), frame = nullptr;
        if (site) site->Release();
        site = s;
        if (site) {
            site->AddRef();
            site->QueryInterface(IID_PPV_ARGS(&frame));
        }
        return S_OK;
    }
    IFACEMETHODIMP GetSite(REFIID id, void** out) override {
        *out = nullptr;
        return site ? site->QueryInterface(id, out) : E_FAIL;
    }
};

// ---------------------------------------------------------------- fabrica

template <class T>
struct Factory : Object<IClassFactory> {
    IFACEMETHODIMP QueryInterface(REFIID id, void** out) override {
        static const QITAB t[] = {QITABENT(Factory, IClassFactory), {}};
        return QISearch(this, t, id, out);
    }
    IFACEMETHODIMP CreateInstance(IUnknown* outer, REFIID id, void** out) override {
        *out = nullptr;
        if (outer) return CLASS_E_NOAGGREGATION;
        T* o = new (std::nothrow) T;
        if (!o) return E_OUTOFMEMORY;
        HRESULT hr = o->QueryInterface(id, out);
        o->Release();
        return hr;
    }
    IFACEMETHODIMP LockServer(BOOL l) override {
        l ? ++g_refs : --g_refs;
        return S_OK;
    }
};

STDAPI DllGetClassObject(REFCLSID c, REFIID id, void** out) {
    *out = nullptr;
    IClassFactory* f = nullptr;
    if (c == CLSID_VyzuaThumb) f = new (std::nothrow) Factory<Thumb>;
    else if (c == CLSID_VyzuaPreview) f = new (std::nothrow) Factory<Preview>;
    else return CLASS_E_CLASSNOTAVAILABLE;
    if (!f) return E_OUTOFMEMORY;
    HRESULT hr = f->QueryInterface(id, out);
    f->Release();
    return hr;
}
STDAPI DllCanUnloadNow() { return g_refs ? S_FALSE : S_OK; }

BOOL WINAPI DllMain(HINSTANCE h, DWORD why, void*) {
    if (why == DLL_PROCESS_ATTACH) {
        g_module = h;
        DisableThreadLibraryCalls(h);
    }
    return TRUE;
}
