#include "viewer.h"

#include <commdlg.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <shobjidl.h>
#include <windowsx.h>

#include <algorithm>
#include <atomic>
#include <cfloat>

namespace vz {

static const UINT WM_LOADED = WM_APP + 20;
static const wchar_t* const kColorNames[] = {L"Original", L"Por malla", L"Por piezas", L"Estudio", L"Normales", L"Arcilla"};
static const wchar_t* const kFinishNames[] = {L"Plástico", L"Metal", L"Semitransparente"};
static const uint32_t kSwatches[8] = {0xFFF2F2F0, 0xFF2B2A28, 0xFF3A3AD8, 0xFF2D86F5, 0xFF3FC8F7, 0xFF5BAA3C, 0xFFF68D4C, 0xFFD0609A};
// Lo ultimo elegido en Estudio vale tambien para las pestanas nuevas.
static Finish g_finish = Finish::Plastic;
static uint32_t g_studioColor = 0xFFF68D4C;
static bool g_studioChosen = false;
static const float kColumn = 310, kSplit = 0.42f;
static float g_column = kColumn, g_split = kSplit;
static const wchar_t* const kWireNames[] = {L"Sólido", L"Con malla", L"Solo malla"};
static const float kBar = 48, kRow = 30, kHead = 44, kFoot = 128;

struct LoadJob {
    std::wstring path;
    HWND target = nullptr;
    std::atomic<bool> cancelled{false}, done{false};
    bool ok = false;
    std::wstring error;
    std::unique_ptr<Model> model;
    std::vector<std::vector<uint32_t>> pieces;
    ColorMode mode = ColorMode::Mesh;
};

ColorMode bestColorMode(const Model& m, std::vector<std::vector<uint32_t>>& pieces) {
    if (m.hasColorInfo) return ColorMode::Original;
    // Una sola malla (tipico en STL): si esta hecha de varias piezas sueltas, se distinguen.
    if (m.meshes.size() == 1 && m.triangles < 2000000) {
        size_t n = pieceColors(m, pieces);
        if (n > 1 && n <= 400) return ColorMode::Piece;
        pieces.clear();
    }
    return ColorMode::Mesh;
}

bool systemDarkTheme() {
    DWORD v = 1, n = sizeof v;
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"AppsUseLightTheme",
                 RRF_RT_REG_DWORD, nullptr, &v, &n);
    return v == 0;
}

static HMODULE thisModule() {
    HMODULE h = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&thisModule), &h);
    return h;
}

// Mantiene cargado el modulo mientras corre: en el panel de vista previa somos una DLL.
static DWORD WINAPI loadThread(void* arg) {
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, reinterpret_cast<LPCWSTR>(&loadThread), &self);
    {
        std::unique_ptr<std::shared_ptr<LoadJob>> holder(static_cast<std::shared_ptr<LoadJob>*>(arg));
        LoadJob& j = **holder;
        try {
            auto m = std::make_unique<Model>();
            j.ok = loadModel(j.path, *m, j.error);
            if (j.ok && !j.cancelled) {
                decodeImages(*m, 4096);
                j.mode = bestColorMode(*m, j.pieces);
                j.model = std::move(m);
            }
        } catch (const std::exception&) {
            j.ok = false;
            j.error = L"No hay memoria suficiente para abrir este modelo.";
        }
        j.done = true;
        if (!j.cancelled) PostMessageW(j.target, WM_LOADED, 0, 0);
    }
    if (self) FreeLibraryAndExitThread(self, 0);
    return 0;
}

static std::wstring number(size_t n) {
    std::wstring s = std::to_wstring(n);
    for (int i = int(s.size()) - 3; i > 0; i -= 3) s.insert(size_t(i), 1, L'.');
    return s;
}
static std::wstring decimal(float v) {
    wchar_t b[32];
    swprintf_s(b, v >= 100 ? L"%.1f" : v >= 1 ? L"%.2f" : L"%.4g", v);
    for (auto& c : b)
        if (c == L'.') c = L',';
    return b;
}
static std::wstring fileName(const std::wstring& p) { return p.substr(dirOf(p).size()); }
static bool inside(D2D1_RECT_F r, float x, float y) { return x >= r.left && x < r.right && y >= r.top && y < r.bottom; }

struct Viewer::Theme {
    D2D1_COLOR_F bar, line, text, dim, hover, active, activeText, tip;
    static const Theme& get(bool dark) {
        using C = D2D1::ColorF;
        static const Theme d{C(0x1D1F24), C(0xFFFFFF, .09f), C(0xECEEF2), C(0xA0A6B2), C(0xFFFFFF, .08f), C(0x2F6FE4), C(0xFFFFFF), C(0x33363E)};
        static const Theme l{C(0xFAFBFC), C(0x000000, .11f), C(0x1C1F26), C(0x5B6270), C(0x000000, .06f), C(0x2563D9), C(0xFFFFFF), C(0xFFFFFF)};
        return dark ? d : l;
    }
};

// ---------------------------------------------------------------- creacion

Viewer* Viewer::create(HWND parent, RECT rc, bool embedded) {
    WNDCLASSEXW wc{sizeof wc};
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = proc;
    wc.hInstance = thisModule();
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"VyzuaViewer";
    RegisterClassExW(&wc);
    auto* v = new Viewer(embedded);
    HWND h = CreateWindowExW(0, wc.lpszClassName, L"Vyzua", WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | WS_TABSTOP, rc.left, rc.top,
                             rc.right - rc.left, rc.bottom - rc.top, parent, nullptr, wc.hInstance, v);
    return h ? v : nullptr;  // si falla, WM_NCDESTROY ya lo ha liberado
}

LRESULT CALLBACK Viewer::proc(HWND h, UINT msg, WPARAM w, LPARAM l) {
    auto* v = reinterpret_cast<Viewer*>(GetWindowLongPtrW(h, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        v = static_cast<Viewer*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
        v->hwnd_ = h;
        SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(v));
    }
    if (!v) return DefWindowProcW(h, msg, w, l);
    if (msg == WM_NCDESTROY) {
        if (v->job_) v->job_->cancelled = true;
        SetWindowLongPtrW(h, GWLP_USERDATA, 0);
        delete v;
        return 0;
    }
    try {
        return v->handle(msg, w, l);
    } catch (const std::exception&) {  // sin memoria: no debe tumbar al anfitrion
        return 0;
    }
}

void Viewer::refreshTheme() {
    opt_.dark = systemDarkTheme();
    redraw();
}

void Viewer::open(const std::wstring& path) {
    if (job_) job_->cancelled = true;
    job_ = std::make_shared<LoadJob>();
    job_->path = path;
    job_->target = hwnd_;
    path_ = path;
    error_.clear();
    auto* arg = new std::shared_ptr<LoadJob>(job_);
    if (HANDLE t = CreateThread(nullptr, 0, loadThread, arg, 0, nullptr)) CloseHandle(t);
    else delete arg, job_.reset(), error_ = L"No se pudo iniciar la carga.";
    if (onPath) onPath(path);
    redraw();
}

void Viewer::loaded() {
    if (!job_ || !job_->done) return;  // aviso de una carga anterior
    auto j = std::move(job_);
    if (j->cancelled) return;
    model_ = std::move(j->model);
    error_ = j->error;
    states_.clear();
    pieces_ = std::move(j->pieces);
    pieceCount_ = 0;
    opt_.selected = -1;
    scroll_ = 0;
    rd_.clear();
    if (model_) {
        states_ = defaultStates(*model_);
        if (rd_.device() && !rd_.upload(*model_)) {
            model_.reset();
            error_ = L"El modelo no cabe en la memoria de la tarjeta gráfica.";
        } else {
            if (!pieces_.empty()) rd_.setPieces(pieces_);
            Camera d;
            cam_.yaw = d.yaw, cam_.pitch = d.pitch;
            opt_.ownColors = model_->hasColorInfo && !g_studioChosen;
            setColor(userColor_ ? opt_.color : j->mode);
            fit();
        }
    }
    redraw();
}

// ---------------------------------------------------------------- dibujo

bool Viewer::device() {
    if (rd_.device() && swap_) return true;
    if (!rd_.init(!embedded_)) return false;
    ComPtr<IDXGIDevice1> dx;
    ComPtr<IDXGIAdapter> ad;
    ComPtr<IDXGIFactory2> fa;
    if (FAILED(rd_.device()->QueryInterface(IID_PPV_ARGS(&dx))) || FAILED(dx->GetAdapter(&ad)) || FAILED(ad->GetParent(IID_PPV_ARGS(&fa))))
        return false;
    dx->SetMaximumFrameLatency(1);
    DXGI_SWAP_CHAIN_DESC1 d{};
    d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    d.SampleDesc.Count = 1;
    d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    d.BufferCount = 2;
    d.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    d.Scaling = DXGI_SCALING_NONE;
    d.Width = d.Height = 8;
    if (FAILED(fa->CreateSwapChainForHwnd(rd_.device(), hwnd_, &d, nullptr, nullptr, swap_.ReleaseAndGetAddressOf()))) return false;
    fa->MakeWindowAssociation(hwnd_, DXGI_MWA_NO_ALT_ENTER);
    bw_ = bh_ = 0;
    if (!d2d_ && FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2d_.GetAddressOf()))) return false;
    if (!dw_) {
        if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(dw_.GetAddressOf()))))
            return false;
        auto mk = [&](const wchar_t* fam, float size, DWRITE_FONT_WEIGHT w, ComPtr<IDWriteTextFormat>& f) {
            dw_->CreateTextFormat(fam, nullptr, w, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size, L"es", &f);
            if (!f) return;
            f->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            f->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            DWRITE_TRIMMING t{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
            ComPtr<IDWriteInlineObject> dots;
            dw_->CreateEllipsisTrimmingSign(f.Get(), &dots);
            f->SetTrimming(&t, dots.Get());
        };
        mk(L"Segoe UI", 13, DWRITE_FONT_WEIGHT_NORMAL, font_);
        mk(L"Segoe UI", 13, DWRITE_FONT_WEIGHT_SEMI_BOLD, bold_);
        mk(L"Segoe UI", 12, DWRITE_FONT_WEIGHT_NORMAL, small_);
        mk(L"Segoe UI", 20, DWRITE_FONT_WEIGHT_SEMI_LIGHT, title_);
        mk(L"Segoe MDL2 Assets", 15, DWRITE_FONT_WEIGHT_NORMAL, icons_);
    }
    if (!font_ || !bold_ || !small_ || !title_ || !icons_) return false;
    if (model_) {
        rd_.upload(*model_);
        if (!pieces_.empty()) rd_.setPieces(pieces_);
    }
    return true;
}

Rect Viewer::area() const {
    RECT r;
    GetClientRect(hwnd_, &r);
    int top = embedded_ ? 0 : int(kBar * scale_), right = int(columnWidth() * scale_);
    return {0, top, std::max(1, int(r.right) - right), std::max(1, int(r.bottom) - top)};
}

void Viewer::paint() {
    RECT r;
    GetClientRect(hwnd_, &r);
    int w = r.right, h = r.bottom;
    if (w < 1 || h < 1 || !device()) return;
    scale_ = float(GetDpiForWindow(hwnd_)) / 96;
    if (w != bw_ || h != bh_ || !rt_) {
        rt_.Reset(), brush_.Reset(), logo_.Reset();
        if (FAILED(swap_->ResizeBuffers(0, UINT(w), UINT(h), DXGI_FORMAT_UNKNOWN, 0))) {
            swap_.Reset();
            return;
        }
        bw_ = w, bh_ = h;
        ComPtr<IDXGISurface> s;
        auto props = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT, {DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE});
        if (FAILED(swap_->GetBuffer(0, IID_PPV_ARGS(&s))) || FAILED(d2d_->CreateDxgiSurfaceRenderTarget(s.Get(), props, &rt_)) ||
            FAILED(rt_->CreateSolidColorBrush(D2D1::ColorF(0), &brush_)))
            return;
        rt_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    }
    rt_->SetDpi(96 * scale_, 96 * scale_);
    ComPtr<ID3D11Texture2D> back;
    if (FAILED(swap_->GetBuffer(0, IID_PPV_ARGS(&back)))) return;
    if (RECT f = folderRect(); folder_ && !EqualRect(&f, &folderAt_)) {
        folderAt_ = f;
        if (onLayout) onLayout();
    }
    opt_.scale = scale_;
    opt_.grid = opt_.color == ColorMode::Studio ? studioGrid_ : baseGrid_;
    rd_.draw(back.Get(), area(), model_.get(), states_, cam_, opt_);
    rt_->BeginDraw();
    drawUi(float(w) / scale_, float(h) / scale_);
    HRESULT hr = rt_->EndDraw();
    if (SUCCEEDED(hr)) hr = swap_->Present(1, 0);
    if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET || hr == D2DERR_RECREATE_TARGET) {
        rt_.Reset(), brush_.Reset(), logo_.Reset(), swap_.Reset();
        rd_ = Renderer();
        redraw();
    }
}

void Viewer::fill(D2D1_RECT_F r, float radius, D2D1_COLOR_F c) {
    brush_->SetColor(c);
    if (radius > 0) rt_->FillRoundedRectangle({r, radius, radius}, brush_.Get());
    else rt_->FillRectangle(r, brush_.Get());
}
void Viewer::text(const std::wstring& s, D2D1_RECT_F r, IDWriteTextFormat* f, D2D1_COLOR_F c, int align) {
    if (r.right <= r.left) return;
    f->SetTextAlignment(align == 0   ? DWRITE_TEXT_ALIGNMENT_LEADING
                        : align == 1 ? DWRITE_TEXT_ALIGNMENT_CENTER
                                     : DWRITE_TEXT_ALIGNMENT_TRAILING);
    brush_->SetColor(c);
    rt_->DrawTextW(s.c_str(), UINT32(s.size()), f, r, brush_.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
}
float Viewer::measure(const std::wstring& s, IDWriteTextFormat* f) {
    ComPtr<IDWriteTextLayout> l;
    DWRITE_TEXT_METRICS m{};
    if (SUCCEEDED(dw_->CreateTextLayout(s.c_str(), UINT32(s.size()), f, 4000, 100, &l))) l->GetMetrics(&m);
    return m.widthIncludingTrailingWhitespace;
}

// Un documento inclinado, con estela a la izquierda y una flecha que se lo lleva a la derecha.
void Viewer::drawDragIcon(float x, float y, D2D1_COLOR_F c, D2D1_COLOR_F accent) {
    D2D1_MATRIX_3X2_F old;
    rt_->GetTransform(&old);
    auto poly = [&](std::initializer_list<D2D1_POINT_2F> p, bool closed, bool solid) {
        ComPtr<ID2D1PathGeometry> g;
        ComPtr<ID2D1GeometrySink> s;
        if (FAILED(d2d_->CreatePathGeometry(&g)) || FAILED(g->Open(&s))) return;
        s->BeginFigure(*p.begin(), solid ? D2D1_FIGURE_BEGIN_FILLED : D2D1_FIGURE_BEGIN_HOLLOW);
        s->AddLines(p.begin() + 1, UINT32(p.size() - 1));
        s->EndFigure(closed ? D2D1_FIGURE_END_CLOSED : D2D1_FIGURE_END_OPEN);
        if (FAILED(s->Close())) return;
        if (solid) rt_->FillGeometry(g.Get(), brush_.Get());
        else rt_->DrawGeometry(g.Get(), brush_.Get(), 1.7f);
    };
    rt_->SetTransform(D2D1::Matrix3x2F::Rotation(8) * D2D1::Matrix3x2F::Translation(x - 3, y) * *D2D1::Matrix3x2F::ReinterpretBaseType(&old));
    brush_->SetColor(c);
    poly({{-10, -14}, {3, -14}, {10, -7}, {10, 14}, {-10, 14}}, true, false);
    poly({{3, -14}, {3, -7}, {10, -7}}, false, false);
    rt_->SetTransform(D2D1::Matrix3x2F::Translation(x, y) * *D2D1::Matrix3x2F::ReinterpretBaseType(&old));
    c.a = .55f;
    brush_->SetColor(c);
    rt_->DrawLine({-25, -6}, {-18, -6}, brush_.Get(), 1.7f);
    rt_->DrawLine({-29, 1}, {-19, 1}, brush_.Get(), 1.7f);
    rt_->DrawLine({-25, 8}, {-20, 8}, brush_.Get(), 1.7f);
    brush_->SetColor(accent);
    rt_->DrawLine({-6, 3}, {17, 3}, brush_.Get(), 3);
    poly({{15, -4}, {25, 3}, {15, 10}}, true, true);
    rt_->SetTransform(old);
}

void Viewer::layout(float w, float h) {
    buttons_.clear();
    if (embedded_) {
        if (!model_) return;
        std::wstring a = std::wstring(L"Color: ") + kColorNames[int(opt_.color)], b = kWireNames[int(opt_.wire)];
        float wa = measure(a, font_.Get()) + 24, wb = measure(b, font_.Get()) + 24, wc = 36, total = wa + wb + wc;
        if (total + 24 > w || h < 90) return;
        float x = (w - total) / 2, y = h - 46;
        auto add = [&](int id, float bw, const wchar_t* icon, std::wstring t, const wchar_t* tip) {
            buttons_.push_back({id, {x, y, x + bw, y + 32}, icon, std::move(t), false, tip});
            x += bw;
        };
        add(CycleColor, wa, nullptr, a, L"Cambiar el modo de color");
        add(CycleWire, wb, nullptr, b, L"Mostrar u ocultar la malla");
        add(Fit, wc, L"\uE9A6", L"", L"Encuadrar el modelo");
        return;
    }
    // Si no cabe todo el texto, los modos menos usados se quitan primero (siguen en el teclado).
    static const wchar_t* tips[] = {L"Materiales y texturas del archivo (1)", L"Un color distinto para cada malla (2)",
                                    L"Un color para cada pieza suelta, aunque sea una sola malla (3)", L"Reflejos y materiales: plástico, metal o semitransparente (4)",
                                    L"Orientación de las superficies (5)",
                                    L"Un solo color neutro (6)"};
    static const wchar_t* wtips[] = {L"Solo superficies (W para alternar)", L"Superficies con sus triángulos (W para alternar)",
                                     L"Solo los triángulos (W para alternar)"};
    for (int drop = 0; drop < 4; drop++) {
        buttons_.clear();
        float x = 8, y = 8;
        auto add = [&](int id, const wchar_t* icon, const wchar_t* t, bool on, const wchar_t* tip) {
            float bw = t ? measure(t, font_.Get()) + (icon ? 44 : 20) : 36;
            buttons_.push_back({id, {x, y, x + bw, y + 32}, icon, t ? t : L"", on, tip});
            x += bw + 2;
        };
        add(Open, L"\uE8E5", drop < 3 ? L"Abrir" : nullptr, false, L"Abrir un modelo (Ctrl+O)");
        x += 14;
        for (int i = 0; i < kColorModes; i++)
            if (!(drop >= 1 && i >= 4)) add(Color0 + i, nullptr, kColorNames[i], int(opt_.color) == i, tips[i]);
        x += 14;
        for (int i = 0; i < 3; i++)
            if (!(drop >= 2 && i == 2)) add(Wire0 + i, nullptr, kWireNames[i], int(opt_.wire) == i, wtips[i]);
        x += 14;
        add(Grid, L"\uF0E2", nullptr, opt_.grid, L"Cuadrícula del suelo (G)");
        add(Fit, L"\uE9A6", nullptr, false, L"Encuadrar el modelo (F)");
        add(Shot, L"\uE722", nullptr, false, L"Guardar imagen (Ctrl+S)");
        if (x + 84 > w && drop < 3) continue;
        x = std::max(x, w - 82);
        add(Panel, L"\uE90D", nullptr, panel_, L"Lista de mallas (P)");
        add(Folder, L"\uED25", nullptr, folder_, L"Explorador de carpetas (E)");
        break;
    }
    // --- sobre la escena: sacar el archivo y, en Estudio, material y color ---
    float vw = w - columnWidth();
    if (model_ && h > 260) buttons_.push_back({DragOut, {14, h - 98, 106, h - 14}, nullptr, L"Arrastrar", false, L"Arrástralo a Creality Print, a una carpeta o a otro programa"});
    studioBar_ = svBox_ = hueBox_ = {};
    if (model_ && opt_.color == ColorMode::Studio && h > 320) {
        float fw[3], total = 0;
        for (int i = 0; i < 3; i++) total += fw[i] = measure(kFinishNames[i], font_.Get()) + 24;
        float sw = 10 * 28, bw = std::max(total, sw) + 16;
        float x = (vw - bw) / 2, y = h - 14 - 80;
        if (x < 118) y -= 96;  // sin sitio al lado del cuadro de arrastrar
        x = std::max(x, 8.0f);
        studioBar_ = {x, y, x + bw, y + 80};
        float cx = x + (bw - total) / 2;
        for (int i = 0; i < 3; i++) buttons_.push_back({Finish0 + i, {cx, y + 6, cx + fw[i], y + 38}, nullptr, kFinishNames[i], int(opt_.finish) == i, nullptr}), cx += fw[i];
        cx = x + (bw - sw) / 2;
        for (int i = 0; i < 10; i++, cx += 28) {
            const wchar_t* tip = i == 0 ? L"Colores del propio modelo" : i == 9 ? L"Elegir cualquier color" : nullptr;
            buttons_.push_back({OwnColors + i, {cx, y + 44, cx + 28, y + 72}, nullptr, L"", false, tip});
        }
        if (picker_) {
            float px = x + (bw - 232) / 2, py = y - 172;
            svBox_ = {px + 12, py + 12, px + 188, py + 152};
            hueBox_ = {px + 200, py + 12, px + 220, py + 152};
        }
    }
    if (panelWidth() > 0) {
        bool hidden = std::any_of(states_.begin(), states_.end(), [](auto& s) { return !s.visible; });
        if (hidden) {
            float bw = measure(L"Mostrar todas", small_.Get()) + 18;
            buttons_.push_back({ShowAll, {w - bw - 10, kBar + 9, w - 10, kBar + 35}, nullptr, L"Mostrar todas", false, nullptr});
        }
    }
}

// Con el explorador abierto las mallas ocupan la parte de arriba de la columna.
float Viewer::panelBottom() const {
    RECT r;
    GetClientRect(hwnd_, &r);
    float h = float(r.bottom) / scale_;
    if (!folder_ || embedded_) return h;
    float top = kBar + kHead + kRow * 2;  // siempre quedan a la vista dos mallas y dos modelos
    return std::round(std::clamp(kBar + (h - kBar) * g_split, top, std::max(top, h - 240)));
}
float Viewer::column() const {
    RECT r;
    GetClientRect(hwnd_, &r);
    return std::round(std::clamp(g_column, 240.0f, std::max(240.0f, float(r.right) / scale_ - 300)));
}
void Viewer::setWalls(int column, int split) {
    g_column = std::clamp(float(column), 240.0f, 4000.0f);
    g_split = std::clamp(float(split) / 1000, 0.05f, 0.95f);
}
void Viewer::walls(int& column, int& split) { column = int(std::lround(g_column)), split = int(std::lround(g_split * 1000)); }
int Viewer::wallAt(float x, float y) const {
    float cw = columnWidth();
    if (cw <= 0 || y < kBar) return 0;
    RECT r;
    GetClientRect(hwnd_, &r);
    float edge = float(r.right) / scale_ - cw;
    if (std::fabs(x - edge) <= 5) return 6;
    return x > edge && folder_ && panelWidth() > 0 && std::fabs(y - panelBottom()) <= 5 ? 7 : 0;
}
void Viewer::dragWall(float x, float y) {
    RECT r;
    GetClientRect(hwnd_, &r);
    float w = float(r.right) / scale_, h = float(r.bottom) / scale_;
    if (drag_ == 6) g_column = w - (x - grab_), g_column = column();
    else g_split = (y - grab_ - kBar) / std::max(1.0f, h - kBar), g_split = (panelBottom() - kBar) / std::max(1.0f, h - kBar);
    redraw();
}
float Viewer::foot() const { return panelBottom() - kBar < kHead + kFoot + kRow * 2 ? 0 : kFoot; }
RECT Viewer::folderRect() const {
    RECT r;
    GetClientRect(hwnd_, &r);
    float top = panelWidth() > 0 ? panelBottom() : kBar;
    return {std::max(0L, r.right - LONG(column() * scale_)), std::min(r.bottom, LONG(top * scale_)), r.right, r.bottom};
}
float Viewer::maxScroll() const {
    float room = panelBottom() - kBar - kHead - foot();
    return std::max(0.0f, float(states_.size()) * kRow - room);
}

void Viewer::drawUi(float w, float h) {
    const Theme& t = Theme::get(opt_.dark);
    layout(w, h);
    Rect a = area();
    D2D1_RECT_F view{0, float(a.y) / scale_, float(a.w) / scale_, h};

    // --- mensajes centrados ---
    if (job_ || !model_) {
        float cy = (view.top + view.bottom) / 2;
        D2D1_RECT_F r1{view.left + 16, cy - 34, view.right - 16, cy}, r2{view.left + 16, cy, view.right - 16, cy + 26};
        if (job_) {
            if (model_) {
                float mw = std::min(measure(L"Abriendo " + fileName(path_) + L"…", font_.Get()) + 32, view.right - 16);
                D2D1_RECT_F pill{(view.right - mw) / 2, view.top + 14, (view.right + mw) / 2, view.top + 44};
                fill(pill, 15, t.tip);
                text(L"Abriendo " + fileName(path_) + L"…", {pill.left + 14, pill.top, pill.right - 14, pill.bottom}, font_.Get(), t.text, 1);
            } else text(L"Abriendo " + fileName(path_) + L"…", r1, embedded_ ? font_.Get() : title_.Get(), t.text, 1);
        } else if (!error_.empty()) {
            text(L"No se pudo mostrar " + fileName(path_), r1, embedded_ ? bold_.Get() : title_.Get(), t.text, 1);
            small_->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
            r2.bottom += 30;
            text(error_, r2, small_.Get(), t.dim, 1);
            small_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        } else if (!embedded_) {
            float side = std::min(260.0f, view.bottom - view.top - 150);
            if (side >= 120) {  // logo encima del texto
                int px = int(side * scale_);
                if (!logo_ || int(logo_->GetPixelSize().width) != px) {
                    logo_.Reset();
                    const Bytes& b = logoPixels(px);
                    if (!b.empty())
                        rt_->CreateBitmap({UINT32(px), UINT32(px)}, b.data(), UINT32(px) * 4,
                                          D2D1::BitmapProperties({DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED}), &logo_);
                }
                if (logo_) {
                    float x = std::round((view.right - side) / 2 * scale_) / scale_, y = std::round((cy - side / 2 - 40) * scale_) / scale_;
                    rt_->DrawBitmap(logo_.Get(), D2D1_RECT_F{x, y, x + float(px) / scale_, y + float(px) / scale_});
                    r1.top += side / 2 + 4, r1.bottom += side / 2 + 4, r2.top += side / 2 + 4, r2.bottom += side / 2 + 4;
                }
            }
            text(L"Arrastra aquí un modelo 3D", r1, title_.Get(), t.text, 1);
            text(L"o pulsa Abrir  ·  OBJ, STL, PLY, OFF, GLB, GLTF, FBX, 3MF, DAE", r2, font_.Get(), t.dim, 1);
        }
    }

    // --- barra ---
    if (!embedded_) {
        fill({0, 0, w, kBar}, 0, t.bar);
        fill({0, kBar - 1, w, kBar}, 0, t.line);
    } else if (!buttons_.empty()) {
        auto bar = t.bar;
        bar.a = 0.92f;
        fill({buttons_.front().r.left - 4, buttons_.front().r.top - 4, buttons_.back().r.right + 4, buttons_.back().r.bottom + 4}, 9, bar);
    }

    // --- panel de mallas ---
    if (float pw = panelWidth(); pw > 0) {
        float x = w - pw, end = panelBottom(), bottom = end - foot();
        fill({x, kBar, w, end}, 0, t.bar);
        fill({x, kBar, x + 1, end}, 0, t.line);
        text(L"Mallas (" + number(states_.size()) + L")", {x + 14, kBar, w - 100, kBar + kHead}, bold_.Get(), t.text);
        scroll_ = std::clamp(scroll_, 0.0f, maxScroll());
        D2D1_RECT_F list{x + 1, kBar + kHead, w, bottom};
        if (list.bottom > list.top) {
            rt_->PushAxisAlignedClip(list, D2D1_ANTIALIAS_MODE_ALIASED);
            POINT cur;
            GetCursorPos(&cur);
            ScreenToClient(hwnd_, &cur);
            int hover = tracking_ && !drag_ ? rowAt(float(cur.x) / scale_, float(cur.y) / scale_) : -1;
            for (size_t i = size_t(scroll_ / kRow); i < states_.size(); i++) {
                float y = list.top + float(i) * kRow - scroll_;
                if (y > list.bottom) break;
                auto& s = states_[i];
                auto& me = model_->meshes[i];
                D2D1_RECT_F row{x + 6, y + 1, w - 10, y + kRow - 1};
                if (int(i) == opt_.selected) {
                    auto c = t.active;
                    c.a = 0.28f;
                    fill(row, 5, c);
                } else if (int(i) == hover) fill(row, 5, t.hover);
                text(s.visible ? L"\uE7B3" : L"\uED1A", {x + 10, y, x + 32, y + kRow}, icons_.Get(), s.visible ? t.text : t.dim, 1);
                uint32_t c = s.color;
                if (opt_.color == ColorMode::Original && me.material >= 0) {
                    auto* k = model_->materials[me.material].color;
                    c = packColor(k[0], k[1], k[2]);
                }
                D2D1_COLOR_F sw{float(c & 255) / 255, float(c >> 8 & 255) / 255, float(c >> 16 & 255) / 255, s.visible ? 1.0f : 0.35f};
                fill({x + 38, y + 8, x + 52, y + 22}, 3, sw);
                std::wstring n = number(me.idx.size() / 3);
                float nw = measure(n, small_.Get());
                text(toWide(me.name), {x + 60, y, w - nw - 26, y + kRow}, font_.Get(), s.visible ? t.text : t.dim);
                text(n, {w - nw - 18, y, w - 16, y + kRow}, small_.Get(), t.dim, 2);
            }
            rt_->PopAxisAlignedClip();
            if (float ms = maxScroll(); ms > 0) {
                float room = list.bottom - list.top, len = std::max(24.0f, room * room / (room + ms)), y = list.top + (room - len) * scroll_ / ms;
                auto c = t.dim;
                c.a = 0.5f;
                fill({w - 7, y, w - 3, y + len}, 2, c);
            }
        }
        fill({x, bottom, w, bottom + 1}, 0, t.line);
        V3 d = model_->mx - model_->mn;
        std::pair<std::wstring, std::wstring> rows[] = {{L"Formato", toWide(model_->format)},
                                                        {L"Triángulos", number(model_->triangles)},
                                                        {L"Vértices", number(model_->vertices)},
                                                        {L"Medidas", decimal(d.x) + L" × " + decimal(d.y) + L" × " + decimal(d.z)}};
        if (opt_.color == ColorMode::Piece && pieceCount_) rows[0] = {L"Piezas sueltas", number(pieceCount_)};
        for (int i = 0; i < 4 && foot() > 0; i++) {
            float y = bottom + 10 + float(i) * 27;
            text(rows[i].first, {x + 14, y, x + 110, y + 26}, small_.Get(), t.dim);
            text(rows[i].second, {x + 96, y, w - 14, y + 26}, small_.Get(), t.text, 2);
        }
    }

    if (int wall = drag_ >= 6 ? drag_ : drag_ ? 0 : hotWall_; wall && columnWidth() > 0) {
        float x = w - columnWidth(), y = panelBottom();
        fill(wall == 6 ? D2D1_RECT_F{x - 2, kBar, x + 1, h} : D2D1_RECT_F{x, y - 3, w, y}, 0, t.active);
    }
    if (studioBar_.right > 0) drawStudio(t);

    // --- botones ---
    for (auto& b : buttons_) {
        bool hot = hot_ == b.id;
        if (b.id >= OwnColors && b.id <= Picker) continue;  // los dibuja drawStudio
        if (b.id == DragOut) {
            auto bg = t.bar;
            bg.a = hot || drag_ == 5 ? 1.0f : 0.9f;
            fill(b.r, 10, bg);
            brush_->SetColor(hot || drag_ == 5 ? t.active : t.dim);
            const float dash[] = {3, 3};
            ComPtr<ID2D1StrokeStyle> ss;
            d2d_->CreateStrokeStyle(D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_FLAT, D2D1_CAP_STYLE_FLAT, D2D1_CAP_STYLE_FLAT, D2D1_LINE_JOIN_MITER, 10,
                                                                D2D1_DASH_STYLE_CUSTOM), dash, 2, &ss);
            rt_->DrawRoundedRectangle({{b.r.left + 5, b.r.top + 5, b.r.right - 5, b.r.bottom - 5}, 7, 7}, brush_.Get(), 1.3f, ss.Get());
            drawDragIcon((b.r.left + b.r.right) / 2, b.r.top + 31, t.text, opt_.dark ? D2D1::ColorF(0x7FB0FF) : t.active);
            text(b.text, {b.r.left, b.r.top + 48, b.r.right, b.r.bottom - 12}, font_.Get(), t.text, 1);
            continue;
        }
        if (b.active) fill(b.r, 6, b.icon ? t.hover : t.active);
        else if (hot) fill(b.r, 6, t.hover);
        auto c = b.active && !b.icon ? t.activeText : b.active ? t.active : t.text;
        if (b.active && b.icon && opt_.dark) c = D2D1::ColorF(0x7FB0FF);
        if (b.icon) text(b.icon, b.text.empty() ? b.r : D2D1_RECT_F{b.r.left + 8, b.r.top, b.r.left + 30, b.r.bottom}, icons_.Get(), c, 1);
        if (!b.text.empty())
            text(b.text, b.icon ? D2D1_RECT_F{b.r.left + 34, b.r.top, b.r.right, b.r.bottom} : b.r, b.id == ShowAll ? small_.Get() : font_.Get(), c,
                 b.icon ? 0 : 1);
    }
    for (auto& b : buttons_)
        if (hot_ == b.id && b.tip && !drag_) {
            float tw = measure(b.tip, small_.Get()) + 20, x = std::clamp((b.r.left + b.r.right - tw) / 2, 4.0f, std::max(4.0f, w - tw - 4));
            float y = b.r.top > kBar + kHead ? b.r.top - 36 : kBar + 6;
            if (tw + 8 > w) break;
            fill({x - 1, y - 1, x + tw + 1, y + 27}, 6, t.line);
            fill({x, y, x + tw, y + 26}, 5, t.tip);
            text(b.tip, {x, y, x + tw, y + 26}, small_.Get(), t.text, 1);
        }
    if (embedded_ && model_ && !job_ && h > 60) {
        std::wstring s = number(model_->triangles) + L" triángulos  ·  " + number(model_->meshes.size()) + (model_->meshes.size() == 1 ? L" malla" : L" mallas");
        text(s, {12, 6, w - 12, 30}, small_.Get(), t.dim);
    }
}

// ---------------------------------------------------------------- acciones

void Viewer::fit(int only) {
    if (!model_) return;
    Rect a = area();
    cam_.fit(*model_, states_, float(a.w) / float(a.h), embedded_ ? 0.12f : 0.18f, only);
    redraw();
}
void Viewer::setColor(ColorMode m) {
    opt_.color = m;
    if (m == ColorMode::Piece && model_) {
        if (pieces_.empty() || !pieceCount_) {
            HCURSOR old = SetCursor(LoadCursorW(nullptr, IDC_WAIT));
            pieceCount_ = pieceColors(*model_, pieces_);
            SetCursor(old);
        }
        if (rd_.device() && !rd_.hasPieces()) rd_.setPieces(pieces_);
    }
    redraw();
}
void Viewer::command(int id) {
    if (id >= Finish0 && id < Finish0 + 3) opt_.finish = g_finish = Finish(id - Finish0);
    else if (id == OwnColors) opt_.ownColors = true, g_studioChosen = false;
    else if (id >= Swatch0 && id < Swatch0 + 8) setStudioColor(kSwatches[id - Swatch0]);
    else if (id >= Color0 && id < Color0 + kColorModes) userColor_ = true, setColor(ColorMode(id - Color0));
    else if (id >= Wire0 && id < Wire0 + 3) opt_.wire = WireMode(id - Wire0);
    else switch (id) {
            case Open: openDialog(); break;
            case Grid: {
                bool& g = opt_.color == ColorMode::Studio ? studioGrid_ : baseGrid_;
                opt_.grid = g = !g;
                break;
            }
            case Picker:
                picker_ = !picker_;
                if (picker_) setStudioColor(opt_.studioColor);
                break;
            case Fit: fit(); break;
            case Shot: saveImage(); break;
            case Panel:
                panel_ = !panel_;
                break;
            case Folder:
                if (onFolder) onFolder();
                break;
            case CycleColor: userColor_ = true, setColor(ColorMode((int(opt_.color) + 1) % kColorModes)); break;
            case CycleWire: opt_.wire = WireMode((int(opt_.wire) + 1) % 3); break;
            case ShowAll:
                for (auto& s : states_) s.visible = true;
                break;
        }
    redraw();
}

int Viewer::rowAt(float x, float y) const {
    RECT r;
    GetClientRect(hwnd_, &r);
    float w = float(r.right) / scale_, h = panelBottom(), pw = panelWidth();
    if (pw <= 0 || x < w - pw || x >= w - 8 || y < kBar + kHead || y >= h - foot()) return -1;
    int i = int((y - kBar - kHead + scroll_) / kRow);
    return i >= 0 && i < int(states_.size()) ? i : -1;
}

int Viewer::pick(float px, float py) const {
    if (!model_) return -1;
    Rect a = area();
    float ty = tanf(cam_.fov / 2), nx = (px - float(a.x)) / float(a.w) * 2 - 1, ny = 1 - (py - float(a.y)) / float(a.h) * 2;
    V3 r, u, b;
    cam_.axes(r, u, b);
    V3 o = cam_.eye(), d = r * (nx * ty * float(a.w) / float(a.h)) + u * (ny * ty) - b;
    int hit = -1;
    float best = FLT_MAX;
    for (size_t k = 0; k < states_.size(); k++) {
        if (!states_[k].visible) continue;
        auto& me = model_->meshes[k];
        for (size_t i = 0; i < me.idx.size(); i += 3) {
            V3 p = me.verts[me.idx[i]].p, e1 = me.verts[me.idx[i + 1]].p - p, e2 = me.verts[me.idx[i + 2]].p - p;
            V3 h = cross(d, e2);
            float det = dot(e1, h);
            if (det == 0) continue;
            V3 s = o - p;
            float uu = dot(s, h) / det;
            if (!(uu >= 0 && uu <= 1)) continue;
            V3 q = cross(s, e1);
            float vv = dot(d, q) / det, t = dot(e2, q) / det;
            if (vv >= 0 && uu + vv <= 1 && t > 0 && t < best) best = t, hit = int(k);
        }
    }
    return hit;
}

void Viewer::click(float x, float y, bool twice) {
    if (int i = rowAt(x, y); i >= 0) {
        RECT r;
        GetClientRect(hwnd_, &r);
        float rx = x - (float(r.right) / scale_ - panelWidth());
        if (rx < 35) states_[i].visible = !states_[i].visible;
        else if (rx < 56) {
            if (!twice) chooseColor(i);
        } else if (twice) opt_.selected = i, fit(i);
        else opt_.selected = opt_.selected == i ? -1 : i;
        redraw();
        return;
    }
    float ax = x * scale_, ay = y * scale_;
    Rect a = area();
    if (!model_ || ax >= float(a.w) || ay < float(a.y)) return;
    int m = pick(ax, ay);
    if (twice) {
        if (m >= 0) opt_.selected = m;
        fit(m);
    } else {
        opt_.selected = m;
        if (m >= 0 && panelWidth() > 0) {  // deja la fila a la vista
            float room = panelBottom() - kBar - kHead - foot(), top = float(m) * kRow;
            if (top < scroll_) scroll_ = top;
            else if (top + kRow > scroll_ + room) scroll_ = top + kRow - room;
        }
    }
    redraw();
}

void Viewer::chooseColor(int i) {
    static COLORREF custom[16];
    CHOOSECOLORW c{sizeof c};
    c.hwndOwner = GetAncestor(hwnd_, GA_ROOT);
    c.rgbResult = states_[i].color & 0xFFFFFF;
    c.lpCustColors = custom;
    c.Flags = CC_FULLOPEN | CC_RGBINIT;
    if (!ChooseColorW(&c)) return;
    states_[i].color = 0xFF000000 | c.rgbResult;
    if (opt_.color != ColorMode::Mesh) userColor_ = true, setColor(ColorMode::Mesh);
    redraw();
}

void Viewer::rowMenu(int i) {
    opt_.selected = i;
    redraw();
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, MF_STRING, 1, L"Mostrar solo esta");
    AppendMenuW(m, MF_STRING, 2, states_[i].visible ? L"Ocultar" : L"Mostrar");
    AppendMenuW(m, MF_STRING, 3, L"Mostrar todas");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, 4, L"Cambiar color…");
    AppendMenuW(m, MF_STRING, 5, L"Encuadrar esta malla");
    POINT p;
    GetCursorPos(&p);
    int c = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, p.x, p.y, 0, hwnd_, nullptr);
    DestroyMenu(m);
    if (i >= int(states_.size())) return;
    if (c == 1)
        for (size_t k = 0; k < states_.size(); k++) states_[k].visible = int(k) == i;
    if (c == 2) states_[i].visible = !states_[i].visible;
    if (c == 3) command(ShowAll);
    if (c == 4) chooseColor(i);
    if (c == 5) fit(i);
    redraw();
}

void Viewer::setStudioColor(uint32_t c) {
    opt_.studioColor = g_studioColor = c;
    opt_.ownColors = false;
    g_studioChosen = true;
    float r = float(c & 255) / 255, g = float(c >> 8 & 255) / 255, b = float(c >> 16 & 255) / 255;
    float hi = std::max({r, g, b}), d = hi - std::min({r, g, b});
    val_ = hi, sat_ = hi > 0 ? d / hi : 0;
    if (d > 0) hue_ = (hi == r ? fmodf((g - b) / d + 6, 6) : hi == g ? (b - r) / d + 2 : (r - g) / d + 4) / 6;
}
static D2D1_COLOR_F hsv(float h, float s, float v) {
    auto f = [&](float n) {
        float k = fmodf(n + h * 6, 6);
        return v - v * s * std::max(0.0f, std::min({k, 4 - k, 1.0f}));
    };
    return {f(5), f(3), f(1), 1};
}
// Arrastre dentro del selector: el modelo cambia al momento.
void Viewer::pickAt(float x, float y) {
    if (drag_ == 3) {
        sat_ = std::clamp((x - svBox_.left) / (svBox_.right - svBox_.left), 0.0f, 1.0f);
        val_ = 1 - std::clamp((y - svBox_.top) / (svBox_.bottom - svBox_.top), 0.0f, 1.0f);
    } else hue_ = std::clamp((y - hueBox_.top) / (hueBox_.bottom - hueBox_.top), 0.0f, 0.9999f);
    auto c = hsv(hue_, sat_, val_);
    opt_.studioColor = g_studioColor = packColor(c.r, c.g, c.b);
    opt_.ownColors = false;
    g_studioChosen = true;
    redraw();
}
void Viewer::drawStudio(const Theme& t) {
    auto rgb = [](uint32_t c) { return D2D1_COLOR_F{float(c & 255) / 255, float(c >> 8 & 255) / 255, float(c >> 16 & 255) / 255, 1}; };
    auto bg = t.bar;
    bg.a = 0.92f;
    fill(studioBar_, 10, bg);
    bool preset = false;
    for (auto& b : buttons_) {
        if (b.id < OwnColors || b.id > Picker) continue;
        D2D1_POINT_2F c{(b.r.left + b.r.right) / 2, (b.r.top + b.r.bottom) / 2};
        bool on = false;
        if (b.id == OwnColors) {  // tres sectores: "los del modelo"
            on = opt_.ownColors;
            static const uint32_t k[3] = {0xF2903D, 0x43B581, 0x4C8DF6};
            for (int i = 0; i < 3; i++) fill({c.x - 9 + float(i) * 6, c.y - 9, c.x - 3 + float(i) * 6, c.y + 9}, 0, D2D1::ColorF(k[i]));
        } else if (b.id == Picker) {
            on = !opt_.ownColors && !preset;
            for (int i = 0; i < 6; i++) fill({c.x - 9 + float(i) * 3, c.y - 9, c.x - 6 + float(i) * 3, c.y + 9}, 0, hsv(float(i) / 6, 0.8f, 1));
        } else {
            on = !opt_.ownColors && opt_.studioColor == kSwatches[b.id - Swatch0];
            preset = preset || on;
            brush_->SetColor(rgb(kSwatches[b.id - Swatch0]));
            rt_->FillEllipse({c, 9, 9}, brush_.Get());
            brush_->SetColor(t.line);
            rt_->DrawEllipse({c, 9, 9}, brush_.Get(), 1);
        }
        if (on || hot_ == b.id) {
            brush_->SetColor(on ? t.active : t.dim);
            rt_->DrawRoundedRectangle({{c.x - 12.5f, c.y - 12.5f, c.x + 12.5f, c.y + 12.5f}, 7, 7}, brush_.Get(), on ? 2.0f : 1.0f);
        }
    }
    if (svBox_.right <= 0) return;
    fill({svBox_.left - 12, svBox_.top - 12, hueBox_.right + 12, svBox_.bottom + 12}, 10, t.bar);
    auto gradient = [&](D2D1_RECT_F r, bool vertical, const D2D1_GRADIENT_STOP* s, UINT n) {
        ComPtr<ID2D1GradientStopCollection> gs;
        ComPtr<ID2D1LinearGradientBrush> g;
        D2D1_POINT_2F a{r.left, r.top}, b = vertical ? D2D1_POINT_2F{r.left, r.bottom} : D2D1_POINT_2F{r.right, r.top};
        if (SUCCEEDED(rt_->CreateGradientStopCollection(s, n, &gs)) && SUCCEEDED(rt_->CreateLinearGradientBrush({a, b}, gs.Get(), &g)))
            rt_->FillRectangle(r, g.Get());
    };
    fill(svBox_, 0, hsv(hue_, 1, 1));
    const D2D1_GRADIENT_STOP white[] = {{0, {1, 1, 1, 1}}, {1, {1, 1, 1, 0}}}, black[] = {{0, {0, 0, 0, 0}}, {1, {0, 0, 0, 1}}};
    gradient(svBox_, false, white, 2);
    gradient(svBox_, true, black, 2);
    D2D1_GRADIENT_STOP hues[7];
    for (int i = 0; i < 7; i++) hues[i] = {float(i) / 6, hsv(i == 6 ? 0 : float(i) / 6, 1, 1)};
    gradient(hueBox_, true, hues, 7);
    D2D1_POINT_2F p{svBox_.left + sat_ * (svBox_.right - svBox_.left), svBox_.top + (1 - val_) * (svBox_.bottom - svBox_.top)};
    brush_->SetColor(D2D1::ColorF(0x000000));
    rt_->DrawEllipse({p, 7, 7}, brush_.Get(), 1);
    brush_->SetColor(D2D1::ColorF(0xFFFFFF));
    rt_->DrawEllipse({p, 6, 6}, brush_.Get(), 1.6f);
    float hy = hueBox_.top + hue_ * (hueBox_.bottom - hueBox_.top);
    rt_->DrawRectangle({hueBox_.left - 2, hy - 2.5f, hueBox_.right + 2, hy + 2.5f}, brush_.Get(), 1.6f);
}

const Bytes& logoPixels(int px) {
    static int size = 0;
    static Bytes out;
    if (px == size) return out;
    size = px;
    out.clear();
    HMODULE mod = thisModule();
    HRSRC r = FindResourceW(mod, MAKEINTRESOURCEW(201), RT_RCDATA);
    HGLOBAL g = r ? LoadResource(mod, r) : nullptr;
    auto* p = g ? static_cast<const uint8_t*>(LockResource(g)) : nullptr;
    if (!p) return out;
    Model m;
    m.images.emplace_back().bytes.assign(p, p + SizeofResource(mod, r));
    decodeImages(m, px);
    Image& im = m.images[0];
    if (im.w != px || im.h != px) return out;
    out = std::move(im.rgba);
    for (size_t i = 0; i < out.size(); i += 4) {
        uint32_t a = out[i + 3], red = out[i];
        out[i] = uint8_t(out[i + 2] * a / 255), out[i + 1] = uint8_t(out[i + 1] * a / 255), out[i + 2] = uint8_t(red * a / 255);
    }
    return out;
}

HRESULT fileDataObject(const std::wstring& path, IDataObject** out) {
    ComPtr<IShellItem> it;
    HRESULT hr = SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(&it));
    return SUCCEEDED(hr) ? it->BindToHandler(nullptr, BHID_DataObject, IID_PPV_ARGS(out)) : hr;
}
void Viewer::dragFile() {
    ComPtr<IDataObject> d;
    if (FAILED(fileDataObject(path_, &d))) {
        MessageBoxW(GetAncestor(hwnd_, GA_ROOT), L"El archivo ya no está en su carpeta original.", L"Vyzua", MB_ICONWARNING);
        return;
    }
    DWORD effect = 0;
    // Sin DROPEFFECT_MOVE: soltarlo en otra carpeta copia, nunca se lleva el original.
    SHDoDragDrop(hwnd_, d.Get(), nullptr, DROPEFFECT_COPY | DROPEFFECT_LINK, &effect);
    hot_ = None;
    redraw();
}

void Viewer::openDialog() {
    ComPtr<IFileOpenDialog> d;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&d)))) return;
    std::wstring all;
    for (auto e : kExtensions) all += (all.empty() ? L"*" : L";*") + std::wstring(e);
    COMDLG_FILTERSPEC f[] = {{L"Modelos 3D", all.c_str()}, {L"Todos los archivos", L"*.*"}};
    d->SetFileTypes(2, f);
    d->SetOptions(FOS_ALLOWMULTISELECT | FOS_FILEMUSTEXIST | FOS_FORCEFILESYSTEM);
    ComPtr<IShellItemArray> items;
    DWORD n = 0;
    if (FAILED(d->Show(GetAncestor(hwnd_, GA_ROOT))) || FAILED(d->GetResults(&items)) || FAILED(items->GetCount(&n))) return;
    std::vector<std::wstring> files;
    for (DWORD i = 0; i < n; i++) {
        ComPtr<IShellItem> it;
        PWSTR p = nullptr;
        if (SUCCEEDED(items->GetItemAt(i, &it)) && SUCCEEDED(it->GetDisplayName(SIGDN_FILESYSPATH, &p))) files.push_back(p), CoTaskMemFree(p);
    }
    if (onOpen && !files.empty()) onOpen(files);
}

void Viewer::saveImage() {
    if (!model_) return;
    ComPtr<IFileSaveDialog> d;
    if (FAILED(CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&d)))) return;
    COMDLG_FILTERSPEC f[] = {{L"Imagen PNG", L"*.png"}};
    d->SetFileTypes(1, f);
    d->SetDefaultExtension(L"png");
    std::wstring n = fileName(path_);
    n.resize(n.size() - extOf(n).size());
    d->SetFileName(n.c_str());
    ComPtr<IShellItem> it;
    PWSTR p = nullptr;
    HWND top = GetAncestor(hwnd_, GA_ROOT);
    if (FAILED(d->Show(top)) || FAILED(d->GetResult(&it)) || FAILED(it->GetDisplayName(SIGDN_FILESYSPATH, &p))) return;
    std::wstring out = p;
    CoTaskMemFree(p);
    Rect a = area();
    int k = std::max(1, std::min({3, 8192 / a.w, 8192 / a.h}));
    ViewOptions o = opt_;
    o.transparent = !o.glass(), o.selected = -1,  // el material transparente necesita un fondo
    o.scale = scale_ * float(k);
    Bytes px;
    bool ok = rd_.image(a.w * k, a.h * k, *model_, states_, cam_, o, px) && savePng(out, a.w * k, a.h * k, px);
    if (!ok) MessageBoxW(top, L"No se pudo guardar la imagen en esa ubicación.", L"Vyzua", MB_ICONWARNING);
    redraw();
}

void Viewer::step(int dir) {
    if (path_.empty() || embedded_) return;
    std::vector<std::wstring> files;
    WIN32_FIND_DATAW fd;
    std::wstring folder = dirOf(path_), cur = fileName(path_);
    HANDLE h = FindFirstFileW((folder + L"*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && isSupported(fd.cFileName)) files.push_back(fd.cFileName);
    while (FindNextFileW(h, &fd));
    FindClose(h);
    std::sort(files.begin(), files.end(), [](auto& a, auto& b) { return StrCmpLogicalW(a.c_str(), b.c_str()) < 0; });
    int n = int(files.size()), at = 0;
    for (int i = 0; i < n; i++)
        if (!_wcsicmp(files[i].c_str(), cur.c_str())) at = i;
    if (n > 1) open(folder + files[(at + dir + n) % n]);
}

// ---------------------------------------------------------------- mensajes

LRESULT Viewer::handle(UINT msg, WPARAM w, LPARAM l) {
    float mx = float(GET_X_LPARAM(l)) / scale_, my = float(GET_Y_LPARAM(l)) / scale_;
    switch (msg) {
        case WM_CREATE:
            scale_ = float(GetDpiForWindow(hwnd_)) / 96;
            opt_.dark = systemDarkTheme();
            baseGrid_ = !embedded_;
            opt_.finish = g_finish;
            opt_.studioColor = g_studioColor;
            if (!embedded_) DragAcceptFiles(hwnd_, TRUE);
            return 0;
        case WM_ERASEBKGND: return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            BeginPaint(hwnd_, &ps);
            paint();
            EndPaint(hwnd_, &ps);
            return 0;
        }
        case WM_SIZE: redraw(); return 0;
        case WM_SHOWWINDOW:
            if (!w) rd_.releaseTargets();  // las pestanas ocultas no gastan memoria de pantalla
            break;
        case WM_DPICHANGED_AFTERPARENT: rt_.Reset(), logo_.Reset(), redraw(); return 0;
        case WM_LOADED: loaded(); return 0;
        case WM_GETDLGCODE: return DLGC_WANTARROWS | DLGC_WANTCHARS;
        case WM_DROPFILES: {
            std::vector<std::wstring> files;
            wchar_t p[4096];
            for (UINT i = 0, n = DragQueryFileW(HDROP(w), ~0u, nullptr, 0); i < n; i++)
                if (DragQueryFileW(HDROP(w), i, p, 4096)) files.push_back(p);
            DragFinish(HDROP(w));
            SetForegroundWindow(GetAncestor(hwnd_, GA_ROOT));
            if (onOpen && !files.empty()) onOpen(files);
            return 0;
        }
        case WM_LBUTTONDOWN: case WM_RBUTTONDOWN: case WM_MBUTTONDOWN: case WM_LBUTTONDBLCLK: {
            SetFocus(hwnd_);
            if (svBox_.right > 0 && inside({svBox_.left - 12, svBox_.top - 12, hueBox_.right + 12, svBox_.bottom + 12}, mx, my)) {
                if (msg == WM_RBUTTONDOWN || msg == WM_MBUTTONDOWN) return 0;
                drag_ = mx < svBox_.right + 6 ? 3 : 4;
                SetCapture(hwnd_);
                pickAt(mx, my);
                return 0;
            }
            if (int wall = wallAt(mx, my); wall && msg != WM_RBUTTONDOWN && msg != WM_MBUTTONDOWN) {
                if (msg == WM_LBUTTONDBLCLK) {  // doble clic: medida original
                    (wall == 6 ? g_column : g_split) = wall == 6 ? kColumn : kSplit;
                    redraw();
                    return 0;
                }
                RECT r;
                GetClientRect(hwnd_, &r);
                grab_ = wall == 6 ? mx - (float(r.right) / scale_ - columnWidth()) : my - panelBottom();
                drag_ = wall;
                SetCapture(hwnd_);
                redraw();
                return 0;
            }
            for (auto& b : buttons_)
                if (inside(b.r, mx, my)) {
                    if (b.id == DragOut) {
                        if (msg != WM_LBUTTONDOWN) return 0;
                        drag_ = 5, moved_ = false;
                        last_ = down_ = {GET_X_LPARAM(l), GET_Y_LPARAM(l)};
                        SetCapture(hwnd_);
                        redraw();
                        return 0;
                    }
                    if (msg == WM_LBUTTONDOWN || msg == WM_LBUTTONDBLCLK) command(b.id);
                    return 0;
                }
            if (int i = rowAt(mx, my); i >= 0) {
                if (msg == WM_RBUTTONDOWN) rowMenu(i);
                else if (msg != WM_MBUTTONDOWN) click(mx, my, msg == WM_LBUTTONDBLCLK);
                return 0;
            }
            if (inside(studioBar_, mx, my)) return 0;
            Rect a = area();
            if (!model_ || GET_X_LPARAM(l) >= a.w || GET_Y_LPARAM(l) < a.y) return 0;
            if (msg == WM_LBUTTONDBLCLK) {
                click(mx, my, true);
                return 0;
            }
            drag_ = msg == WM_LBUTTONDOWN && !(w & MK_SHIFT) ? 1 : 2;
            moved_ = false;
            last_ = down_ = {GET_X_LPARAM(l), GET_Y_LPARAM(l)};
            SetCapture(hwnd_);
            return 0;
        }
        case WM_LBUTTONUP: case WM_RBUTTONUP: case WM_MBUTTONUP:
            if (drag_) {
                bool sel = msg == WM_LBUTTONUP && !moved_ && drag_ <= 2;
                ReleaseCapture();
                if (sel) click(mx, my, false);
            }
            return 0;
        case WM_SETCURSOR: {
            POINT p;
            GetCursorPos(&p);
            ScreenToClient(hwnd_, &p);
            int wall = drag_ ? drag_ : LOWORD(l) == HTCLIENT ? wallAt(float(p.x) / scale_, float(p.y) / scale_) : 0;
            if (wall < 6) break;
            SetCursor(LoadCursorW(nullptr, wall == 6 ? IDC_SIZEWE : IDC_SIZENS));
            return TRUE;
        }
        case WM_CAPTURECHANGED: drag_ = 0, redraw(); return 0;
        case WM_MOUSEMOVE: {
            if (!tracking_) {
                TRACKMOUSEEVENT t{sizeof t, TME_LEAVE, hwnd_, 0};
                tracking_ = TrackMouseEvent(&t) != 0;
            }
            POINT p{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
            if (drag_ >= 6) {
                dragWall(mx, my);
                return 0;
            }
            if (drag_ == 3 || drag_ == 4) {
                pickAt(mx, my);
                return 0;
            }
            if (drag_) {
                if (!moved_ && abs(p.x - down_.x) + abs(p.y - down_.y) < int(4 * scale_)) return 0;
                moved_ = true;
                if (drag_ == 5) {
                    ReleaseCapture();
                    dragFile();
                    return 0;
                }
                float dx = float(p.x - last_.x), dy = float(p.y - last_.y);
                if (drag_ == 1) {
                    cam_.yaw -= dx * 0.0075f / scale_;
                    cam_.pitch = std::clamp(cam_.pitch + dy * 0.0075f / scale_, -1.55f, 1.55f);
                } else {
                    V3 r, u, b;
                    cam_.axes(r, u, b);
                    float k = 2 * cam_.dist * tanf(cam_.fov / 2) / float(area().h);
                    cam_.target = cam_.target - r * (dx * k) + u * (dy * k);
                }
                last_ = p;
                redraw();
                return 0;
            }
            if (int wall = wallAt(mx, my); wall != hotWall_) hotWall_ = wall, redraw();
            int hot = None;
            for (auto& b : buttons_)
                if (inside(b.r, mx, my)) hot = b.id;
            if (hot != hot_ || rowAt(mx, my) != rowAt(float(last_.x) / scale_, float(last_.y) / scale_)) hot_ = hot, redraw();
            last_ = p;
            return 0;
        }
        case WM_MOUSELEAVE: tracking_ = false, hot_ = None, hotWall_ = 0, redraw(); return 0;
        case WM_MOUSEWHEEL: {
            POINT p{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
            ScreenToClient(hwnd_, &p);
            float n = float(GET_WHEEL_DELTA_WPARAM(w)) / 120;
            Rect a = area();
            if (p.x >= a.w) scroll_ = std::clamp(scroll_ - n * kRow * 3, 0.0f, maxScroll());
            else if (model_) {
                float size = length(model_->mx - model_->mn) + 1e-6f, old = cam_.dist;
                cam_.dist = std::clamp(old * expf(-n * 0.16f), size * 1e-4f, size * 60);
                // El punto bajo el cursor se queda quieto.
                V3 r, u, b;
                cam_.axes(r, u, b);
                float ty = tanf(cam_.fov / 2) * (old - cam_.dist);
                float nx = (float(p.x) / float(a.w) * 2 - 1) * float(a.w) / float(a.h), ny = 1 - float(p.y - a.y) / float(a.h) * 2;
                cam_.target = cam_.target + r * (nx * ty) + u * (ny * ty);
            }
            redraw();
            return 0;
        }
        case WM_KEYDOWN: {
            bool ctrl = GetKeyState(VK_CONTROL) < 0;
            if (ctrl && w == 'O' && !embedded_) command(Open);
            else if (ctrl && w == 'S' && !embedded_) command(Shot);
            else if (ctrl) break;
            else if (w >= '1' && w < '1' + kColorModes) command(Color0 + int(w - '1'));
            else if (w == 'W') command(CycleWire);
            else if (w == 'G') command(Grid);
            else if (w == 'F') command(Fit);
            else if (w == 'P' && !embedded_) command(Panel);
            else if (w == 'E' && !embedded_) command(Folder);
            else if (w == 'H' && opt_.selected >= 0) states_[opt_.selected].visible = !states_[opt_.selected].visible, redraw();
            else if (w == VK_ESCAPE && picker_) picker_ = false, redraw();
            else if (w == VK_ESCAPE && opt_.selected >= 0) opt_.selected = -1, redraw();
            else if (w == VK_LEFT) step(-1);
            else if (w == VK_RIGHT) step(1);
            else break;
            return 0;
        }
    }
    return DefWindowProcW(hwnd_, msg, w, l);
}

}  // namespace vz
