#include "browser.h"

#include <shlobj.h>
#include <shlwapi.h>
#include <shobjidl.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <set>
#include <thread>

#include "../render/viewer.h"
#include "../shell/thumb_launch.h"

using Microsoft::WRL::ComPtr;

static const UINT WM_LISTED = WM_APP + 30, WM_THUMB = WM_APP + 31;
static const float kBar = 48, kHead = 40, kThumb = 64, kField = 8, kNav = 32;
static const wchar_t* const kComputer = L"Este equipo";

struct Browser::Listing {
    HWND target = nullptr;
    int request = 0, how = New;
    std::wstring path, base;     // lo pedido y la carpeta desde la que se pide
    std::wstring folder, file;   // resultado; file = la direccion era un modelo
    std::wstring error;
    std::vector<Entry> items;
};
struct Browser::Thumb {
    std::wstring path;
    uint64_t time = 0;
    int px = 0;
    std::vector<uint8_t> pixels;  // vacio si no hay miniatura
};
struct Browser::Queue {
    std::mutex m;
    std::condition_variable cv;
    HWND target = nullptr;
    bool quit = false;
    std::deque<Thumb> want;       // solo lo que esta a la vista; se rehace al dibujar
    std::set<std::wstring> busy;  // hasta que la ventana recoge el resultado
};

static bool same(const std::wstring& a, const std::wstring& b) { return !_wcsicmp(a.c_str(), b.c_str()); }
static bool inside(const D2D1_RECT_F& r, float x, float y) { return x >= r.left && x < r.right && y >= r.top && y < r.bottom; }
// Sin barra final, salvo en la raiz de una unidad.
static std::wstring trimmed(std::wstring p) {
    for (auto& c : p)
        if (c == L'/') c = L'\\';
    if (p.size() == 2 && p[1] == L':') p += L'\\';
    while (p.size() > 3 && p.back() == L'\\') p.pop_back();
    return p;
}
static std::wstring join(const std::wstring& dir, const std::wstring& name) { return dir.empty() || dir.back() == L'\\' ? dir + name : dir + L"\\" + name; }
static std::wstring leaf(const std::wstring& p) {
    if (p.empty()) return kComputer;
    std::wstring n = p.substr(vz::dirOf(p).size());
    return n.empty() ? p : n;
}

// ---------------------------------------------------------------- segundo plano

// Una carpeta de red puede tardar: nunca se lee en el hilo de la ventana.
void Browser::listFolder(Listing& j) {
    std::wstring p = j.path;
    if (j.how == New) {  // puede venir escrita a mano
        PathRemoveBlanksW(p.data());
        p.resize(wcslen(p.c_str()));
        if (p.size() > 1 && p.front() == L'"' && p.back() == L'"') p = p.substr(1, p.size() - 2);
        if (same(p, kComputer)) p.clear();
        wchar_t b[4096];
        DWORD n = ExpandEnvironmentStringsW(p.c_str(), b, 4096);
        if (n && n <= 4096) p = b;
        if (p.size() == 2 && p[1] == L':') p += L'\\';
        if (!p.empty() && PathIsRelativeW(p.c_str())) p = join(j.base, p);
        n = p.empty() ? 0 : GetFullPathNameW(p.c_str(), 4096, b, nullptr);
        if (n && n < 4096) p = b;
    }
    p = trimmed(p);
    if (p.empty()) {
        wchar_t b[512]{};
        GetLogicalDriveStringsW(511, b);
        for (wchar_t* d = b; *d; d += wcslen(d) + 1) {
            wchar_t label[MAX_PATH + 1]{};
            bool remote = GetDriveTypeW(d) == DRIVE_REMOTE;  // una unidad desconectada se haria esperar
            if (!remote) GetVolumeInformationW(d, label, MAX_PATH, nullptr, nullptr, nullptr, nullptr, 0);
            Entry e;
            e.path = d, e.dir = true;
            e.name = std::wstring(*label ? label : remote ? L"Unidad de red" : L"Disco") + L" (" + std::wstring(d, 2) + L")";
            j.items.push_back(std::move(e));
        }
        return;
    }
    DWORD a = GetFileAttributesW(p.c_str());
    if (a == INVALID_FILE_ATTRIBUTES) {
        j.error = L"No se encuentra esa carpeta";
        return;
    }
    if (!(a & FILE_ATTRIBUTE_DIRECTORY)) {
        if (!vz::isSupported(p)) {
            j.error = L"Ese archivo no es un modelo compatible";
            return;
        }
        j.file = p;
        p = trimmed(vz::dirOf(p));
    }
    j.folder = p;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileExW(join(p, L"*").c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
    if (h == INVALID_HANDLE_VALUE) {
        if (GetLastError() != ERROR_FILE_NOT_FOUND) j.error = L"No se puede abrir esa carpeta";
        return;
    }
    do {
        bool dir = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_HIDDEN || !wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
        if (!dir && !vz::isSupported(fd.cFileName)) continue;
        Entry e;
        e.name = fd.cFileName, e.path = join(p, e.name), e.dir = dir;
        e.size = uint64_t(fd.nFileSizeHigh) << 32 | fd.nFileSizeLow;
        e.time = uint64_t(fd.ftLastWriteTime.dwHighDateTime) << 32 | fd.ftLastWriteTime.dwLowDateTime;
        j.items.push_back(std::move(e));
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    std::sort(j.items.begin(), j.items.end(),
              [](const Entry& x, const Entry& y) { return x.dir != y.dir ? x.dir : StrCmpLogicalW(x.name.c_str(), y.name.c_str()) < 0; });
}

static bool bitmapPixels(HBITMAP bmp, int& w, int& h, std::vector<uint8_t>& out) {
    BITMAP b{};
    if (!GetObjectW(bmp, sizeof b, &b) || b.bmWidth < 1 || b.bmHeight < 1 || b.bmWidth > 2048 || b.bmHeight > 2048) return false;
    w = b.bmWidth, h = b.bmHeight;
    out.assign(size_t(w) * h * 4, 0);
    BITMAPINFO bi{};
    bi.bmiHeader = {sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB, 0, 0, 0, 0, 0};
    HDC dc = GetDC(nullptr);
    int n = GetDIBits(dc, bmp, 0, UINT(h), out.data(), &bi, DIB_RGB_COLORS);
    ReleaseDC(nullptr, dc);
    if (n != h) return false;
    bool alpha = false;
    for (size_t i = 3; i < out.size() && !alpha; i += 4) alpha = out[i] != 0;
    if (!alpha)
        for (size_t i = 3; i < out.size(); i += 4) out[i] = 255;
    return true;
}

void Browser::thumbWorker(std::shared_ptr<Queue> q) {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    for (;;) {
        auto t = std::make_unique<Thumb>();
        {
            std::unique_lock<std::mutex> l(q->m);
            q->cv.wait(l, [&] { return q->quit || !q->want.empty(); });
            if (q->quit) break;
            *t = std::move(q->want.front());
            q->want.pop_front();
            q->busy.insert(t->path);
        }
        try {
            // Primero la miniatura de Windows (tiene cache); si no hay, se dibuja aparte.
            HBITMAP bmp = nullptr;
            ComPtr<IShellItemImageFactory> f;
            if (SUCCEEDED(SHCreateItemFromParsingName(t->path.c_str(), nullptr, IID_PPV_ARGS(&f))))
                f->GetImage({t->px, t->px}, SIIGBF_THUMBNAILONLY, &bmp);
            wchar_t exe[MAX_PATH];
            DWORD n = GetModuleFileNameW(nullptr, exe, MAX_PATH);
            if (!bmp && n && n < MAX_PATH && !(vz::extOf(t->path) == L".obj" && compilerObject(t->path.c_str()))) bmp = renderThumb(exe, t->path, t->px);
            int w = 0, h = 0;
            if (bmp && bitmapPixels(bmp, w, h, t->pixels)) {
                if (w != h) {  // se centra en un cuadrado
                    int s = std::max(w, h);
                    std::vector<uint8_t> sq(size_t(s) * s * 4, 0);
                    for (int y = 0; y < h; y++) memcpy(&sq[(size_t(y + (s - h) / 2) * s + (s - w) / 2) * 4], &t->pixels[size_t(y) * w * 4], size_t(w) * 4);
                    t->pixels = std::move(sq), w = s;
                }
                t->px = w;
            } else t->pixels.clear();
            if (bmp) DeleteObject(bmp);
        } catch (const std::exception&) {
            t->pixels.clear();
        }
        if (PostMessageW(q->target, WM_THUMB, 0, reinterpret_cast<LPARAM>(t.get()))) t.release();
    }
    if (SUCCEEDED(com)) CoUninitialize();
}

// ---------------------------------------------------------------- ventana

bool Browser::create(HWND parent) {
    WNDCLASSEXW wc{sizeof wc};
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"VyzuaBrowser";
    RegisterClassExW(&wc);
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2d_.GetAddressOf())) ||
        FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(dw_.GetAddressOf()))))
        return false;
    auto mk = [&](const wchar_t* fam, float size, DWRITE_FONT_WEIGHT w, bool wrap, bool center, ComPtr<IDWriteTextFormat>& f) {
        if (FAILED(dw_->CreateTextFormat(fam, nullptr, w, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size, L"es", &f))) return false;
        f->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        f->SetWordWrapping(wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
        if (center) f->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        DWRITE_TRIMMING t{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
        ComPtr<IDWriteInlineObject> dots;
        dw_->CreateEllipsisTrimmingSign(f.Get(), &dots);
        f->SetTrimming(&t, dots.Get());
        return true;
    };
    const auto normal = DWRITE_FONT_WEIGHT_NORMAL;
    if (!mk(L"Segoe UI", 13, normal, false, false, text_) || !mk(L"Segoe UI", 13, DWRITE_FONT_WEIGHT_SEMI_BOLD, false, false, bold_) ||
        !mk(L"Segoe UI", 12, normal, false, false, small_) || !mk(L"Segoe UI", 13, normal, true, false, name_) ||
        !mk(L"Segoe UI", 12, normal, true, true, center_) || !mk(L"Segoe MDL2 Assets", 14, normal, false, true, icons_))
        return false;
    queue_ = std::make_shared<Queue>();
    if (!CreateWindowExW(0, wc.lpszClassName, L"Explorador", WS_CHILD | WS_CLIPSIBLINGS | WS_CLIPCHILDREN | (on_ ? WS_VISIBLE : 0), 0, 0, 10, 10, parent,
                         nullptr, wc.hInstance, this))
        return false;
    edit_ = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, 0, 0, 10, 10, hwnd_, nullptr, wc.hInstance, nullptr);
    if (!edit_) return false;
    SendMessageW(edit_, EM_SETLIMITTEXT, 4000, 0);
    SHAutoComplete(edit_, SHACF_FILESYS_DIRS | SHACF_AUTOSUGGEST_FORCE_ON | SHACF_AUTOAPPEND_FORCE_OFF);
    refreshTheme();
    queue_->target = hwnd_;
    for (int i = 0; i < 2; i++) std::thread(thumbWorker, queue_).detach();
    return true;
}

void Browser::show(bool on) {
    on_ = on;
    ShowWindow(hwnd_, on ? SW_SHOWNA : SW_HIDE);
}
void Browser::refreshTheme() {
    dark_ = vz::systemDarkTheme();
    if (field_) DeleteObject(field_);
    field_ = CreateSolidBrush(dark_ ? RGB(0x2A, 0x2D, 0x34) : RGB(0xFF, 0xFF, 0xFF));
    InvalidateRect(edit_, nullptr, TRUE);
    redraw();
}

void Browser::place() {
    if (!edit_) return;
    RECT r;
    GetClientRect(hwnd_, &r);
    float s = scale();
    if (font_) DeleteObject(font_);
    font_ = CreateFontW(-int(std::lround(13 * s)), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    SendMessageW(edit_, WM_SETFONT, reinterpret_cast<WPARAM>(font_), FALSE);
    int x = int((kField + kNav * 3 + 10) * s), h = int(19 * s);
    MoveWindow(edit_, x, int(kBar * s) / 2 - h / 2, std::max(1, int(r.right) - x - int((kField + 8) * s)), h, TRUE);
    if (GetFocus() != edit_) scrollAddress();
}
void Browser::scrollAddress() {
    int n = GetWindowTextLengthW(edit_);
    SendMessageW(edit_, EM_SETSEL, 0, 0);
    SendMessageW(edit_, EM_SETSEL, WPARAM(n), n);  // el final de la ruta es lo que interesa
    SendMessageW(edit_, EM_SCROLLCARET, 0, 0);
}
void Browser::showAddress() {
    SetWindowTextW(edit_, folder_.empty() ? kComputer : folder_.c_str());
    scrollAddress();
}

// ---------------------------------------------------------------- navegacion

void Browser::go(const std::wstring& path, int how) {
    auto j = std::make_unique<Listing>();
    j->target = hwnd_, j->request = ++request_, j->how = how, j->path = path, j->base = folder_;
    pending_ = request_;
    std::thread([](std::unique_ptr<Listing> k) {
        SetThreadErrorMode(SEM_FAILCRITICALERRORS, nullptr);
        try {
            listFolder(*k);
        } catch (const std::exception&) {
            k->error = L"No se puede abrir esa carpeta";
        }
        if (PostMessageW(k->target, WM_LISTED, 0, reinterpret_cast<LPARAM>(k.get()))) k.release();
    }, std::move(j)).detach();
    redraw();
}

void Browser::listed(Listing& j) {
    if (j.request != pending_) return;  // ya se pidio otra carpeta
    pending_ = 0;
    if (!j.error.empty()) {
        if (j.how == Refresh) return;
        note_ = j.error;
        if (history_.empty()) go(L"", New);  // la carpeta guardada ya no existe
        redraw();
        return;
    }
    // Lo que no ha cambiado conserva su miniatura.
    for (auto& e : j.items) {
        if (e.dir) continue;
        for (auto& o : items_)
            if (o.state && o.time == e.time && o.size == e.size && o.path == e.path) {
                e.state = o.state, e.px = o.px, e.pixels = std::move(o.pixels), e.bitmap = o.bitmap;
                break;
            }
    }
    items_ = std::move(j.items);
    hot_ = press_ = None;
    if (j.how != Refresh) {
        bool moved = history_.empty() || !same(folder_, j.folder);
        folder_ = j.folder;
        note_.clear();
        if (j.how >= 0 && j.how < int(history_.size())) at_ = j.how;
        else if (moved) {
            history_.resize(size_t(at_ + 1));
            history_.push_back(folder_);
            at_ = int(history_.size()) - 1;
        }
        scroll_ = 0;
        showAddress();
        reveal();
    }
    redraw();
    if (!j.file.empty() && onOpen) onOpen(j.file, false);
}

void Browser::start(const std::wstring& folder) { go(folder, New); }
void Browser::refresh() {
    if (on_ && !pending_ && at_ >= 0) go(folder_, Refresh);
}
void Browser::follow(const std::wstring& path) {
    if (path == current_) return;
    current_ = path;
    if (!path.empty()) {
        std::wstring dir = trimmed(vz::dirOf(path));
        if (at_ < 0 || pending_ || !same(dir, folder_)) go(dir, New);
        else reveal();
    }
    redraw();
}

bool Browser::enabled(int id) const {
    if (id == Back) return at_ > 0;
    if (id == Forward) return at_ + 1 < int(history_.size());
    return id == Up && !folder_.empty();
}
void Browser::command(int id) {
    if (!enabled(id)) return;
    if (id == Back) go(history_[size_t(at_ - 1)], at_ - 1);
    else if (id == Forward) go(history_[size_t(at_ + 1)], at_ + 1);
    else {
        std::wstring up = PathIsRootW(folder_.c_str()) ? L"" : trimmed(vz::dirOf(folder_));
        go(up == L"\\" ? L"" : up, New);
    }
}

bool Browser::key(const MSG& m) {
    if (m.message == WM_SYSKEYDOWN && on_ && (m.wParam == VK_LEFT || m.wParam == VK_RIGHT || m.wParam == VK_UP)) {
        command(m.wParam == VK_LEFT ? Back : m.wParam == VK_RIGHT ? Forward : Up);
        return true;
    }
    if (m.message != WM_KEYDOWN || m.hwnd != edit_ || (m.wParam != VK_RETURN && m.wParam != VK_ESCAPE)) return false;
    if (m.wParam == VK_RETURN) {
        std::wstring s(size_t(GetWindowTextLengthW(edit_)) + 1, 0);
        s.resize(size_t(GetWindowTextW(edit_, s.data(), int(s.size()))));
        go(s, New);
    } else note_.clear(), showAddress(), redraw();
    if (onLeave) onLeave();
    return true;
}

// ---------------------------------------------------------------- lista

float Browser::rowTop(int i) const {
    float y = 0;
    for (int k = 0; k < i; k++) y += rowHeight(items_[size_t(k)]);
    return y;
}
float Browser::room() const {
    RECT r;
    GetClientRect(hwnd_, &r);
    return std::max(0.0f, float(r.bottom) / scale() - kBar - kHead - 4);
}
float Browser::maxScroll() const { return std::max(0.0f, rowTop(int(items_.size())) - room()); }
void Browser::reveal() {
    for (int i = 0; i < int(items_.size()); i++)
        if (!items_[size_t(i)].dir && same(items_[size_t(i)].path, current_)) {
            float y = rowTop(i), h = rowHeight(items_[size_t(i)]);
            if (y < scroll_) scroll_ = y;
            else if (y + h > scroll_ + room()) scroll_ = y + h - room();
        }
    scroll_ = std::clamp(scroll_, 0.0f, maxScroll());
}
int Browser::hit(float x, float y) const {
    if (y >= 8 && y < 40)
        for (int i = 0; i < 3; i++)
            if (x >= kField + float(i) * kNav && x < kField + float(i + 1) * kNav) return Back - i;
    if (y < kBar + kHead || y >= kBar + kHead + room() || x < 1) return None;
    float at = y - kBar - kHead + scroll_;
    for (int i = 0; i < int(items_.size()); i++) {
        at -= rowHeight(items_[size_t(i)]);
        if (at < 0) return i;
    }
    return None;
}

static std::wstring details(const std::wstring& path, uint64_t size, uint64_t time) {
    std::wstring s = vz::extOf(path).substr(1);
    for (auto& c : s) c = wchar_t(towupper(c));
    wchar_t b[64];
    StrFormatByteSizeW(LONGLONG(size), b, 64);
    s += std::wstring(L"  ·  ") + b;
    FILETIME ft{DWORD(time), DWORD(time >> 32)};
    SYSTEMTIME u, l;
    if (FileTimeToSystemTime(&ft, &u) && SystemTimeToTzSpecificLocalTime(nullptr, &u, &l) &&
        GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, DATE_SHORTDATE, &l, nullptr, b, 64, nullptr))
        s += std::wstring(L"  ·  ") + b;
    return s;
}

void Browser::paint() {
    RECT rc;
    GetClientRect(hwnd_, &rc);
    float dpi = 96 * scale();
    D2D1_SIZE_U size{UINT32(rc.right), UINT32(rc.bottom)};
    if (!rc.right || !rc.bottom) return;
    if (!rt_) {
        for (auto& e : items_) e.bitmap.Reset();
        if (FAILED(d2d_->CreateHwndRenderTarget(D2D1::RenderTargetProperties(), D2D1::HwndRenderTargetProperties(hwnd_, size), &rt_))) return;
    }
    rt_->Resize(size);
    rt_->SetDpi(dpi, dpi);
    using C = D2D1::ColorF;
    C bar = dark_ ? C(0x1D1F24) : C(0xFAFBFC), line = dark_ ? C(0xFFFFFF, .09f) : C(0x000000, .11f), text = dark_ ? C(0xECEEF2) : C(0x1C1F26),
      dim = dark_ ? C(0xA0A6B2) : C(0x5B6270), hover = dark_ ? C(0xFFFFFF, .08f) : C(0x000000, .06f), active = dark_ ? C(0x2F6FE4) : C(0x2563D9),
      field = dark_ ? C(0x2A2D34) : C(0xFFFFFF), warn = dark_ ? C(0xFF9B8A) : C(0xB3261E), folder = dark_ ? C(0xE8B84A) : C(0xC98A12), tip = dark_ ? C(0x33363E) : C(0xFFFFFF);
    ComPtr<ID2D1SolidColorBrush> b;
    std::deque<Thumb> want;
    rt_->BeginDraw();
    rt_->Clear(bar);
    rt_->CreateSolidColorBrush(text, &b);
    if (b) {
        float W = float(rc.right) * 96 / dpi, H = float(rc.bottom) * 96 / dpi;
        auto fill = [&](D2D1_RECT_F r, float radius, const D2D1_COLOR_F& c) {
            b->SetColor(c);
            if (radius > 0) rt_->FillRoundedRectangle({r, radius, radius}, b.Get());
            else rt_->FillRectangle(r, b.Get());
        };
        auto draw = [&](const std::wstring& s, D2D1_RECT_F r, IDWriteTextFormat* f, const D2D1_COLOR_F& c) {
            if (r.right <= r.left) return;
            b->SetColor(c);
            rt_->DrawTextW(s.c_str(), UINT32(s.size()), f, r, b.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
        };
        // --- lista ---
        scroll_ = std::clamp(scroll_, 0.0f, maxScroll());
        D2D1_RECT_F list{1, kBar + kHead, W, kBar + kHead + room()};
        rt_->PushAxisAlignedClip(list, D2D1_ANTIALIAS_MODE_ALIASED);
        seen_ = false;
        int models = 0, px = int(std::lround(kThumb * dpi / 96));
        float y = list.top - scroll_;
        for (int i = 0; i < int(items_.size()); i++) {
            Entry& e = items_[size_t(i)];
            float h = rowHeight(e), top = y;
            models += !e.dir;
            y += h;
            if (y <= list.top || top >= list.bottom) continue;
            D2D1_RECT_F row{7, top + 1, W - 11, y - 1};
            bool on = !e.dir && same(e.path, current_);
            if (on) {
                seen_ = top >= list.top - 1 && y <= list.bottom + 1;
                auto c = active;
                c.a = .28f;
                fill(row, 6, c);
            } else if (hot_ == i) fill(row, 6, hover);
            if (e.dir) {
                if (folder_.empty()) draw(L"\uEDA2", {row.left + 6, top, row.left + 30, y}, icons_.Get(), dim);
                else {
                    float fx = row.left + 9, fy = top + 9;
                    fill({fx, fy, fx + 8, fy + 6}, 1.5f, folder);
                    fill({fx, fy + 2, fx + 18, fy + 14}, 2, folder);
                }
                draw(e.name, {row.left + 38, top, row.right - 6, y}, text_.Get(), text);
                continue;
            }
            D2D1_RECT_F box{row.left + 5, top + (h - kThumb) / 2, row.left + 5 + kThumb, top + (h + kThumb) / 2};
            fill(box, 5, dark_ ? C(0xFFFFFF, .05f) : C(0x000000, .05f));
            if (e.state == 1 && !e.bitmap)
                rt_->CreateBitmap({UINT32(e.px), UINT32(e.px)}, e.pixels.data(), UINT32(e.px) * 4,
                                  D2D1::BitmapProperties({DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED}), &e.bitmap);
            if (e.bitmap) rt_->DrawBitmap(e.bitmap.Get(), box);
            else draw(e.state == 2 ? L"\uE7BA" : L"\uE712", box, icons_.Get(), dim);
            if (!e.state) want.push_back({e.path, e.time, px, {}});
            draw(e.name, {box.right + 10, top + 6, row.right - 6, top + 46}, name_.Get(), text);
            draw(details(e.path, e.size, e.time), {box.right + 10, top + 48, row.right - 6, y - 6}, small_.Get(), dim);
        }
        rt_->PopAxisAlignedClip();
        if (float ms = maxScroll(); ms > 0) {
            float rm = list.bottom - list.top, len = std::max(24.0f, rm * rm / (rm + ms)), at = list.top + (rm - len) * scroll_ / ms;
            auto c = dim;
            c.a = .5f;
            fill({W - 7, at, W - 3, at + len}, 2, c);
        }
        if (!models && !folder_.empty() && !pending_) {
            float at = std::max(y, list.top) + 12;
            draw(L"No hay modelos 3D en esta carpeta", {16, at, W - 16, at + 30}, center_.Get(), dim);
        }
        // --- titulo o aviso ---
        std::wstring count = folder_.empty() ? L"" : std::to_wstring(models) + (models == 1 ? L" modelo" : L" modelos");
        if (!note_.empty()) draw(note_, {14, kBar, W - 14, kBar + kHead}, small_.Get(), warn);
        else {
            draw(at_ < 0 ? L"Abriendo…" : leaf(folder_), {14, kBar, W - 96, kBar + kHead}, bold_.Get(), text);
            small_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
            draw(count, {W - 96, kBar, W - 14, kBar + kHead}, small_.Get(), dim);
            small_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        }
        // --- barra: atras, adelante, subir y direccion ---
        D2D1_RECT_F bx{kField, 8, W - kField, 40};
        fill(bx, 7, field);
        b->SetColor(line);
        rt_->DrawRoundedRectangle({{bx.left + .5f, bx.top + .5f, bx.right - .5f, bx.bottom - .5f}, 7, 7}, b.Get(), 1);
        fill({bx.left + kNav * 3 + 1, bx.top + 7, bx.left + kNav * 3 + 2, bx.bottom - 7}, 0, line);
        static const wchar_t* icon[] = {L"\uE72B", L"\uE72A", L"\uE74A"};
        static const wchar_t* tips[] = {L"Atrás (Alt+←)", L"Adelante (Alt+→)", L"Subir a la carpeta anterior (Alt+↑)"};
        for (int i = 0; i < 3; i++) {
            D2D1_RECT_F r{bx.left + float(i) * kNav + 2, bx.top + 2, bx.left + float(i + 1) * kNav, bx.bottom - 2};
            bool can = enabled(Back - i);
            if (can && hot_ == Back - i) fill(r, 5, hover);
            auto c = text;
            if (!can) c.a = .3f;
            draw(icon[i], r, icons_.Get(), c);
        }
        fill({0, kBar - 1, W, kBar}, 0, line);
        fill({0, 0, 1, H}, 0, line);
        fill({0, 0, W, 1}, 0, line);
        if (hot_ <= Back) {
            float tw = hot_ == Up ? 236.f : 126.f, x = kField;
            fill({x - 1, kBar + 3, x + tw + 1, kBar + 31}, 6, line);
            fill({x, kBar + 4, x + tw, kBar + 30}, 5, tip);
            draw(tips[Back - hot_], {x, kBar + 4, x + tw, kBar + 30}, center_.Get(), text);
        }
    }
    if (rt_->EndDraw() == D2DERR_RECREATE_TARGET) rt_.Reset(), redraw();
    {
        std::lock_guard<std::mutex> l(queue_->m);
        queue_->want.clear();
        for (auto& t : want)
            if (!queue_->busy.count(t.path)) queue_->want.push_back(std::move(t));
    }
    queue_->cv.notify_all();
}

void Browser::menu(int i) {
    std::wstring path = items_[size_t(i)].path;
    bool dir = items_[size_t(i)].dir;
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, MF_STRING, 1, L"Abrir");
    if (!dir) AppendMenuW(m, MF_STRING, 2, L"Abrir en una pestaña nueva\tCtrl+clic");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, 3, L"Mostrar en el Explorador de Windows");
    POINT p;
    GetCursorPos(&p);
    int c = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, p.x, p.y, 0, hwnd_, nullptr);
    DestroyMenu(m);
    if (c == 1 && dir) go(path, New);
    else if (c == 1 || c == 2) onOpen(path, c == 2);
    else if (c == 3)
        if (PIDLIST_ABSOLUTE id = ILCreateFromPathW(path.c_str())) SHOpenFolderAndSelectItems(id, 0, nullptr, 0), ILFree(id);
}

LRESULT CALLBACK Browser::proc(HWND h, UINT msg, WPARAM w, LPARAM l) {
    if (msg == WM_NCCREATE) {
        auto* t = static_cast<Browser*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
        t->hwnd_ = h;
        SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(t));
    }
    auto* t = reinterpret_cast<Browser*>(GetWindowLongPtrW(h, GWLP_USERDATA));
    return t ? t->handle(msg, w, l) : DefWindowProcW(h, msg, w, l);
}

LRESULT Browser::handle(UINT msg, WPARAM w, LPARAM l) {
    POINT p{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
    auto at = [&] { return hit(float(p.x) / scale(), float(p.y) / scale()); };
    switch (msg) {
        case WM_ERASEBKGND: return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            BeginPaint(hwnd_, &ps);
            paint();
            EndPaint(hwnd_, &ps);
            return 0;
        }
        case WM_SIZE: case WM_DPICHANGED_AFTERPARENT: 
            place();
            if (seen_) reveal();  // el modelo abierto no se pierde al encoger la lista
            redraw();
            return 0;
        case WM_NCHITTEST: {  // los bordes son las paredes que mueve el visor
            ScreenToClient(hwnd_, &p);
            if (float(p.x) < 5 * scale() || float(p.y) < 5 * scale()) return HTTRANSPARENT;
            break;
        }
        case WM_CTLCOLOREDIT:
            SetTextColor(HDC(w), dark_ ? RGB(0xEC, 0xEE, 0xF2) : RGB(0x1C, 0x1F, 0x26));
            SetBkColor(HDC(w), dark_ ? RGB(0x2A, 0x2D, 0x34) : RGB(0xFF, 0xFF, 0xFF));
            return LRESULT(field_);
        case WM_COMMAND:
            if (HIWORD(w) == EN_SETFOCUS) PostMessageW(edit_, EM_SETSEL, 0, -1);  // lista para pegar otra ruta
            return 0;
        case WM_LISTED: {
            std::unique_ptr<Listing> j(reinterpret_cast<Listing*>(l));
            listed(*j);
            return 0;
        }
        case WM_THUMB: {
            std::unique_ptr<Thumb> t(reinterpret_cast<Thumb*>(l));
            {
                std::lock_guard<std::mutex> k(queue_->m);
                queue_->busy.erase(t->path);
            }
            for (auto& e : items_)
                if (!e.dir && e.path == t->path && e.time == t->time) {
                    e.state = t->pixels.empty() ? 2 : 1, e.px = t->px, e.pixels = std::move(t->pixels);
                    break;
                }
            redraw();
            return 0;
        }
        case WM_LBUTTONDOWN: case WM_LBUTTONDBLCLK: case WM_MBUTTONDOWN:
            if (GetFocus() == edit_ && onLeave) onLeave();
            press_ = at();
            pressCtrl_ = msg == WM_MBUTTONDOWN || (w & MK_CONTROL);
            down_ = p;
            if (press_ != None) SetCapture(hwnd_);
            return 0;
        case WM_LBUTTONUP: case WM_MBUTTONUP: {
            int i = press_;
            bool tab = pressCtrl_;
            ReleaseCapture();
            if (i == None) return 0;
            if (at() != i) return 0;
            if (i <= Back) command(i);
            else if (items_[size_t(i)].dir) go(std::wstring(items_[size_t(i)].path), New);
            else if (onOpen) onOpen(std::wstring(items_[size_t(i)].path), tab);
            return 0;
        }
        case WM_CAPTURECHANGED: press_ = None; return 0;
        case WM_RBUTTONUP:
            if (int i = at(); i >= 0) menu(i);
            return 0;
        case WM_XBUTTONUP: command(GET_XBUTTON_WPARAM(w) == XBUTTON1 ? Back : Forward); return TRUE;
        case WM_MOUSEMOVE: {
            if (!tracking_) {
                TRACKMOUSEEVENT t{sizeof t, TME_LEAVE, hwnd_, 0};
                tracking_ = TrackMouseEvent(&t) != 0;
            }
            if (press_ >= 0 && !items_[size_t(press_)].dir && abs(p.x - down_.x) + abs(p.y - down_.y) > int(5 * scale())) {
                std::wstring path = items_[size_t(press_)].path;  // sacar el archivo sin abrirlo
                ReleaseCapture();
                ComPtr<IDataObject> d;
                DWORD effect = 0;
                if (SUCCEEDED(vz::fileDataObject(path, &d))) SHDoDragDrop(hwnd_, d.Get(), nullptr, DROPEFFECT_COPY | DROPEFFECT_LINK, &effect);
                return 0;
            }
            int i = at();
            if (i != hot_) hot_ = i, redraw();
            return 0;
        }
        case WM_MOUSELEAVE: tracking_ = false, hot_ = None, redraw(); return 0;
        case WM_MOUSEWHEEL:
            scroll_ = std::clamp(scroll_ - float(GET_WHEEL_DELTA_WPARAM(w)) * 0.8f, 0.0f, maxScroll());
            redraw();
            return 0;
        case WM_DESTROY: {
            std::lock_guard<std::mutex> k(queue_->m);
            queue_->quit = true;
            queue_->cv.notify_all();
            return 0;
        }
    }
    return DefWindowProcW(hwnd_, msg, w, l);
}
