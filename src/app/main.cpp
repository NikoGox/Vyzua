// Vyzua.exe
//   Vyzua.exe [archivos...]                      abre cada archivo en una pestana
//   Vyzua.exe --thumb <px> <handle> <archivo>    uso interno: miniatura para VyzuaShell.dll
//   Vyzua.exe --png <salida> <px> <archivo> [modo 0-5] [malla 0-2] [material 0-2]   exporta una imagen
#include <windows.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <shlobj.h>

#include <algorithm>

#include "../render/viewer.h"
#include "../shell/thumb_protocol.h"
#include "browser.h"
#include "splash.h"
#include "tabs.h"

using namespace vz;

static bool renderFile(const std::wstring& path, int px, int mode, int wire, int finish, Bytes& out) {
    Model m;
    std::wstring err;
    if (!loadModel(path, m, err)) return false;
    ViewOptions o;
    std::vector<std::vector<uint32_t>> pieces;
    o.color = bestColorMode(m, pieces);
    if (mode >= 0) {
        o.color = ColorMode(mode);
        if (o.color == ColorMode::Piece) pieceColors(m, pieces);
    }
    if (o.color == ColorMode::Original || o.color == ColorMode::Studio) decodeImages(m, 1024);
    o.wire = WireMode(wire);
    o.finish = Finish(finish);
    o.ownColors = m.hasColorInfo;
    o.transparent = !o.glass();
    Renderer r;
    if (!r.init() || !r.upload(m)) return false;
    if (!pieces.empty()) r.setPieces(pieces);
    auto st = defaultStates(m);
    Camera cam;
    cam.fit(m, st, 1, 0.03f);
    // Se dibuja al doble y se reduce: bordes limpios tambien en iconos pequenos.
    int k = px <= 512 ? 2 : 1;
    o.scale = float(k);
    Bytes big;
    if (!r.image(px * k, px * k, m, st, cam, o, big)) return false;
    if (k == 1) {
        out = std::move(big);
        return true;
    }
    out.resize(size_t(px) * px * 4);
    size_t row = size_t(px) * 8;
    for (size_t y = 0; y < size_t(px); y++)
        for (size_t x = 0; x < size_t(px) * 4; x++) {
            const uint8_t* s = &big[y * 2 * row + (x / 4) * 8 + x % 4];
            out[y * px * 4 + x] = uint8_t((s[0] + s[4] + s[row] + s[row + 4] + 2) / 4);
        }
    return true;
}

static int thumbMain(int px, HANDLE map, const wchar_t* path) {
    SetPriorityClass(GetCurrentProcess(), BELOW_NORMAL_PRIORITY_CLASS);
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    if (px < 16 || px > kThumbMax) return 2;
    auto* view = static_cast<uint8_t*>(MapViewOfFile(map, FILE_MAP_WRITE, 0, 0, sizeof(ThumbHeader) + size_t(px) * px * 4));
    if (!view) return 3;
    Bytes b;
    if (!renderFile(path, px, -1, 0, 0, b)) return 1;
    memcpy(view + sizeof(ThumbHeader), b.data(), b.size());
    reinterpret_cast<ThumbHeader*>(view)->ready = kThumbReady;
    // Salida directa: no merece la pena esperar a que el controlador grafico se descargue.
    TerminateProcess(GetCurrentProcess(), 0);
    return 0;
}

// ---------------------------------------------------------------- ventana principal

namespace {

const ULONG_PTR kOpenMessage = 0x56495A41;  // WM_COPYDATA: rutas separadas por '\0'

const wchar_t* const kSettings = L"Software\\Vyzua";

struct Tab {
    Viewer* view = nullptr;   // se crea (y el modelo se carga) al mostrar la pestana por primera vez
    std::wstring path;
};

struct App {
    HWND main = nullptr;
    TabBar bar;
    Browser browser;
    std::vector<Tab> tabs;
    int active = -1;

    static bool same(const std::wstring& a, const std::wstring& b) { return !_wcsicmp(a.c_str(), b.c_str()); }

    void sync() {
        std::vector<TabBar::Item> items;
        for (auto& t : tabs) items.push_back({t.path.empty() ? L"Nueva pestaña" : t.path.substr(dirOf(t.path).size()), t.path});
        bar.set(std::move(items), active);
        const std::wstring& p = tabs[size_t(active)].path;
        SetWindowTextW(main, p.empty() ? L"Vyzua" : (p.substr(dirOf(p).size()) + L" - Vyzua").c_str());
        browser.follow(p);
    }
    // El explorador va encima del visor, en el hueco que este le deja bajo las mallas.
    void placeBrowser() {
        if (!browser.visible() || active < 0 || !tabs[size_t(active)].view) return;
        RECT v = viewRect(), f = tabs[size_t(active)].view->folderRect();
        SetWindowPos(browser.hwnd(), HWND_TOP, v.left + f.left, v.top + f.top, f.right - f.left, f.bottom - f.top, SWP_NOACTIVATE);
    }
    RECT viewRect() const {
        RECT r;
        GetClientRect(main, &r);
        r.top = std::min(r.bottom, LONG(bar.height()));
        return r;
    }
    void layout() {
        RECT r;
        GetClientRect(main, &r);
        MoveWindow(bar.hwnd(), 0, 0, r.right, bar.height(), TRUE);
        RECT v = viewRect();
        if (active < 0 || !tabs[size_t(active)].view) return;
        MoveWindow(tabs[size_t(active)].view->hwnd(), v.left, v.top, v.right - v.left, v.bottom - v.top, TRUE);
        placeBrowser();
    }
    void toggleBrowser() {
        browser.show(!browser.visible());
        DWORD on = browser.visible();
        RegSetKeyValueW(HKEY_CURRENT_USER, kSettings, L"Explorador", REG_DWORD, &on, sizeof on);
        layout();
        for (auto& t : tabs)
            if (t.view) t.view->setFolder(browser.visible());
        browser.refresh();
        focusView();
    }
    void focusView() {
        if (active >= 0 && tabs[size_t(active)].view) SetFocus(tabs[size_t(active)].view->hwnd());
    }
    // Clic en el explorador: cambia el modelo de la pestana actual, salvo que ya este abierto en otra.
    void show(const std::wstring& path, bool newTab) {
        for (size_t i = 0; i < tabs.size(); i++)
            if (same(tabs[i].path, path)) {
                activate(int(i));
                return;
            }
        if (newTab || active < 0 || !tabs[size_t(active)].view) open({path});
        else tabs[size_t(active)].view->open(path), focusView();
    }
    Tab* find(Viewer* v) {
        for (auto& t : tabs)
            if (t.view == v) return &t;
        return nullptr;
    }
    void activate(int i) {
        if (i < 0 || i >= int(tabs.size())) return;
        Viewer* old = active >= 0 && active < int(tabs.size()) ? tabs[size_t(active)].view : nullptr;
        active = i;
        Tab& t = tabs[size_t(i)];
        if (!t.view) {
            Viewer* v = t.view = Viewer::create(main, viewRect(), false);
            if (!v) return;
            v->onPath = [this, v](const std::wstring& p) {
                if (Tab* k = find(v)) k->path = p, sync();
            };
            v->onOpen = [this](const std::vector<std::wstring>& f) { open(f); };
            v->onFolder = [this] { toggleBrowser(); };
            v->setFolder(browser.visible());
            v->onLayout = [this, v] {
                if (active >= 0 && tabs[size_t(active)].view == v) placeBrowser();
            };
            if (!t.path.empty()) v->open(std::wstring(t.path));
        }
        layout();
        ShowWindow(t.view->hwnd(), SW_SHOW);
        if (old && old != t.view) ShowWindow(old->hwnd(), SW_HIDE);
        SetFocus(t.view->hwnd());
        sync();
    }
    void add() {
        tabs.push_back({});
        activate(int(tabs.size()) - 1);
    }
    void open(const std::vector<std::wstring>& files) {
        int show = -1;
        for (auto& f : files) {
            wchar_t full[4096];
            DWORD n = GetFullPathNameW(f.c_str(), 4096, full, nullptr);
            std::wstring p = n && n < 4096 ? full : f;
            int at = -1;
            for (size_t i = 0; i < tabs.size(); i++)
                if (same(tabs[i].path, p)) at = int(i);
            if (at < 0 && active >= 0 && tabs[size_t(active)].path.empty()) {  // aprovecha la pestana vacia
                at = active;
                tabs[size_t(at)].path = p;
                if (tabs[size_t(at)].view) tabs[size_t(at)].view->open(p);
            } else if (at < 0) {
                tabs.push_back({nullptr, p});
                at = int(tabs.size()) - 1;
            }
            if (show < 0) show = at;
        }
        activate(show);
    }
    void close(int i) {
        if (i < 0 || i >= int(tabs.size())) return;
        if (tabs.size() == 1) {
            if (tabs[0].path.empty()) {
                DestroyWindow(main);
                return;
            }
            tabs.push_back({});  // cerrar el ultimo modelo deja la pagina de inicio
        }
        Viewer* v = tabs[size_t(i)].view;
        bool current = i == active;
        tabs.erase(tabs.begin() + i);
        if (active > i || active >= int(tabs.size())) active--;
        if (current) {
            int next = active;
            active = -1;
            activate(next);
        } else sync();
        if (v) DestroyWindow(v->hwnd());
    }
    void move(int from, int to) {
        if (from == to || from < 0 || to < 0 || from >= int(tabs.size()) || to >= int(tabs.size())) return;
        Tab t = tabs[size_t(from)];
        tabs.erase(tabs.begin() + from);
        tabs.insert(tabs.begin() + to, t);
        active = to;
        sync();
    }
    // Atajos de navegador; el resto de teclas las atiende el visor.
    bool key(const MSG& m) {
        if (m.message != WM_KEYDOWN || GetKeyState(VK_CONTROL) >= 0 || GetKeyState(VK_MENU) < 0) return false;
        int n = int(tabs.size());
        if (m.wParam == 'T') add();
        else if (m.wParam == 'W' || m.wParam == VK_F4) close(active);
        else if (m.wParam == VK_TAB) activate((active + (GetKeyState(VK_SHIFT) < 0 ? n - 1 : 1)) % n);
        else if (m.wParam >= '1' && m.wParam <= '8') activate(int(m.wParam - '1'));
        else if (m.wParam == '9') activate(n - 1);
        else return false;
        return true;
    }
} g_app;

void darkTitle(HWND h) {
    BOOL d = systemDarkTheme();
    DwmSetWindowAttribute(h, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &d, sizeof d);
}

LRESULT CALLBACK mainProc(HWND h, UINT msg, WPARAM w, LPARAM l) {
    bool ready = g_app.active >= 0;
    switch (msg) {
        case WM_SIZE:
            if (ready && w != SIZE_MINIMIZED) g_app.layout();
            return 0;
        case WM_SETFOCUS:
            if (ready) g_app.focusView();
            return 0;
        case WM_ACTIVATE:
            if (ready && LOWORD(w) != WA_INACTIVE && !HIWORD(w)) g_app.browser.refresh();  // archivos nuevos o cambiados
            break;
        case WM_ERASEBKGND: return 1;
        case WM_GETMINMAXINFO: {
            float s = float(GetDpiForWindow(h)) / 96;
            reinterpret_cast<MINMAXINFO*>(l)->ptMinTrackSize = {LONG(640 * s), LONG(460 * s)};
            return 0;
        }
        case WM_DPICHANGED: {
            auto* r = reinterpret_cast<RECT*>(l);
            SetWindowPos(h, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
            return 0;
        }
        case WM_SETTINGCHANGE:
            darkTitle(h);
            g_app.bar.redraw();
            g_app.browser.refreshTheme();
            for (auto& t : g_app.tabs)
                if (t.view) t.view->refreshTheme();
            return 0;
        case WM_COPYDATA: {  // otra copia de Vyzua nos pasa sus archivos
            auto* c = reinterpret_cast<COPYDATASTRUCT*>(l);
            if (!c || c->dwData != kOpenMessage || c->cbData % 2 || !ready) return 0;
            std::wstring all(static_cast<const wchar_t*>(c->lpData), c->cbData / 2);
            std::vector<std::wstring> files;
            for (size_t i = 0, e; i < all.size(); i = e + 1) {
                e = std::min(all.find(L'\0', i), all.size());
                if (e > i) files.push_back(all.substr(i, e - i));
            }
            if (IsIconic(h)) ShowWindow(h, SW_RESTORE);
            SetForegroundWindow(h);
            if (!files.empty()) g_app.open(files);
            return 1;
        }
        case WM_DESTROY: {
            if (const std::wstring& f = g_app.browser.folder(); !f.empty())
                RegSetKeyValueW(HKEY_CURRENT_USER, kSettings, L"Carpeta", REG_SZ, f.c_str(), DWORD((f.size() + 1) * 2));
            int column, split;
            Viewer::walls(column, split);
            RegSetKeyValueW(HKEY_CURRENT_USER, kSettings, L"Columna", REG_DWORD, &column, sizeof column);
            RegSetKeyValueW(HKEY_CURRENT_USER, kSettings, L"Reparto", REG_DWORD, &split, sizeof split);
            g_app.active = -1;
            g_app.tabs.clear();
            PostQuitMessage(0);
            return 0;
        }
    }
    return DefWindowProcW(h, msg, w, l);
}

// Si ya hay una ventana abierta, le entrega los archivos como pestanas nuevas.
bool handOver(const std::vector<std::wstring>& files) {
    std::wstring all;
    for (auto& f : files) all += f + L'\0';
    for (int i = 0; i < 40; i++) {  // la otra copia puede estar aun arrancando
        if (HWND h = FindWindowW(L"VyzuaMain", nullptr)) {
            DWORD pid = 0;
            GetWindowThreadProcessId(h, &pid);
            AllowSetForegroundWindow(pid);
            COPYDATASTRUCT c{kOpenMessage, DWORD(all.size() * 2), all.data()};
            DWORD_PTR r = 0;
            if (SendMessageTimeoutW(h, WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&c), SMTO_ABORTIFHUNG, 5000, &r) && r == 1) return true;
        }
        Sleep(50);
    }
    return false;
}

}  // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int show) {
    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    OleInitialize(nullptr);  // incluye COM; hace falta para arrastrar archivos hacia fuera
    if (argc == 5 && !wcscmp(argv[1], L"--thumb"))
        return thumbMain(_wtoi(argv[2]), reinterpret_cast<HANDLE>(uintptr_t(_wcstoui64(argv[3], nullptr, 10))), argv[4]);
    if (argc >= 5 && !wcscmp(argv[1], L"--png")) {
        Bytes b;
        int px = std::clamp(_wtoi(argv[3]), 16, 4096);
        auto arg = [&](int i, int lo, int hi) { return argc > i ? std::clamp(_wtoi(argv[i]), lo, hi) : lo; };
        return renderFile(argv[4], px, arg(5, -1, kColorModes - 1), arg(6, 0, 2), arg(7, 0, 2), b) && savePng(argv[2], px, px, b) ? 0 : 1;
    }

    std::vector<std::wstring> files;
    for (int i = 1; i < argc; i++) {
        wchar_t full[4096];
        DWORD n = GetFullPathNameW(argv[i], 4096, full, nullptr);
        files.push_back(n && n < 4096 ? full : argv[i]);
    }
    CreateMutexW(nullptr, FALSE, L"Local\\VyzuaVentanaUnica");
    if (GetLastError() == ERROR_ALREADY_EXISTS && handOver(files)) return 0;

    WNDCLASSEXW wc{sizeof wc};
    wc.lpfnWndProc = mainProc;
    wc.hInstance = inst;
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"VyzuaMain";
    RegisterClassExW(&wc);
    float s = float(GetDpiForSystem()) / 96;
    RECT wa;
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    int ww = std::min(int(1280 * s), int(wa.right - wa.left)), wh = std::min(int(860 * s), int(wa.bottom - wa.top));
    HWND h = CreateWindowExW(0, wc.lpszClassName, L"Vyzua", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, wa.left + (wa.right - wa.left - ww) / 2,
                             wa.top + (wa.bottom - wa.top - wh) / 2, ww, wh, nullptr, nullptr, inst, nullptr);
    if (!h) return 1;
    darkTitle(h);
    g_app.main = h;
    if (!g_app.bar.create(h)) return 1;
    g_app.bar.onSelect = [](int i) { g_app.activate(i); };
    g_app.bar.onClose = [](int i) { g_app.close(i); };
    g_app.bar.onMove = [](int a, int b) { g_app.move(a, b); };
    g_app.bar.onNew = [] { g_app.add(); };
    DWORD on = 1, n = sizeof on;
    RegGetValueW(HKEY_CURRENT_USER, kSettings, L"Explorador", RRF_RT_REG_DWORD, nullptr, &on, &n);
    int column, split;
    Viewer::walls(column, split);
    n = sizeof column;
    RegGetValueW(HKEY_CURRENT_USER, kSettings, L"Columna", RRF_RT_REG_DWORD, nullptr, &column, &n);
    n = sizeof split;
    RegGetValueW(HKEY_CURRENT_USER, kSettings, L"Reparto", RRF_RT_REG_DWORD, nullptr, &split, &n);
    Viewer::setWalls(column, split);
    g_app.browser.onOpen = [](const std::wstring& p, bool tab) { g_app.show(p, tab); };
    g_app.browser.onLeave = [] { g_app.focusView(); };
    if (!g_app.browser.create(h)) return 1;
    g_app.browser.show(on != 0);
    if (files.empty()) {
        wchar_t dir[4096]{};
        n = sizeof dir;
        PWSTR docs = nullptr;
        if (RegGetValueW(HKEY_CURRENT_USER, kSettings, L"Carpeta", RRF_RT_REG_SZ, nullptr, dir, &n) == ERROR_SUCCESS) g_app.browser.start(dir);
        else if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Documents, 0, nullptr, &docs))) g_app.browser.start(docs);
        CoTaskMemFree(docs);
        g_app.add();
    }
    else g_app.open(files);
    if (g_app.active < 0 || !g_app.tabs[size_t(g_app.active)].view) return 1;
    ShowWindow(h, show);
    // En la pagina de inicio el logo ya esta a la vista.
    if (!files.empty() && !IsIconic(h)) showSplash(h);
    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0) > 0) {
        if (g_app.active >= 0 && GetAncestor(m.hwnd, GA_ROOT) == h && (g_app.browser.key(m) || g_app.key(m))) continue;
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    return 0;
}
