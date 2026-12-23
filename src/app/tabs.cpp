#include "tabs.h"

#include <windowsx.h>

#include <algorithm>
#include <cmath>

#include "../render/viewer.h"

using Microsoft::WRL::ComPtr;

static const float kHeight = 38, kMaxTab = 220, kMinTab = 96, kPlus = 40;

bool TabBar::create(HWND parent) {
    WNDCLASSEXW wc{sizeof wc};
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"VyzuaTabs";
    RegisterClassExW(&wc);
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2d_.GetAddressOf())) ||
        FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(dw_.GetAddressOf()))))
        return false;
    auto mk = [&](const wchar_t* fam, float size, ComPtr<IDWriteTextFormat>& f) {
        if (FAILED(dw_->CreateTextFormat(fam, nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size, L"es", &f)))
            return false;
        f->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        f->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        return true;
    };
    if (!mk(L"Segoe UI", 12.5f, font_) || !mk(L"Segoe MDL2 Assets", 9.5f, icons_)) return false;
    icons_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
    DWRITE_TRIMMING t{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
    ComPtr<IDWriteInlineObject> dots;
    dw_->CreateEllipsisTrimmingSign(font_.Get(), &dots);
    font_->SetTrimming(&t, dots.Get());
    return CreateWindowExW(0, wc.lpszClassName, L"Pestañas", WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS, 0, 0, 10, 10, parent, nullptr, wc.hInstance, this) != nullptr;
}

int TabBar::height() const { return int(std::lround(kHeight * float(GetDpiForWindow(hwnd_)) / 96)); }
float TabBar::width() const {
    RECT r;
    GetClientRect(hwnd_, &r);
    return float(r.right) * 96 / float(GetDpiForWindow(hwnd_));
}
float TabBar::tabWidth() const { return std::clamp((width() - kPlus - 6) / float(std::max<size_t>(1, items_.size())), kMinTab, kMaxTab); }
float TabBar::maxScroll() const { return std::max(0.0f, tabWidth() * float(items_.size()) - (width() - kPlus - 6)); }

void TabBar::set(std::vector<Item> items, int active) {
    items_ = std::move(items);
    active_ = active;
    float w = tabWidth(), room = width() - kPlus - 6, x = float(active) * w;  // la activa siempre a la vista
    if (x < scroll_) scroll_ = x;
    if (x + w > scroll_ + room) scroll_ = x + w - room;
    scroll_ = std::clamp(scroll_, 0.0f, maxScroll());
    redraw();
}

int TabBar::hit(float x, bool& cross) const {
    cross = false;
    float w = tabWidth(), end = 6 + w * float(items_.size()) - scroll_;
    float plus = std::min(end, width() - kPlus);
    if (x >= plus) return x < plus + kPlus ? kNew : kNone;
    int i = int((x - 6 + scroll_) / w);
    if (x < 6 || i < 0 || i >= int(items_.size())) return kNone;
    cross = x > 6 + float(i + 1) * w - scroll_ - 30;
    return i;
}

void TabBar::paint() {
    RECT rc;
    GetClientRect(hwnd_, &rc);
    float dpi = float(GetDpiForWindow(hwnd_));
    D2D1_SIZE_U size{UINT32(rc.right), UINT32(rc.bottom)};
    if (!rt_ && FAILED(d2d_->CreateHwndRenderTarget(D2D1::RenderTargetProperties(), D2D1::HwndRenderTargetProperties(hwnd_, size), &rt_))) return;
    rt_->Resize(size);
    rt_->SetDpi(dpi, dpi);
    bool dark = vz::systemDarkTheme();
    using C = D2D1::ColorF;
    C back = dark ? C(0x121317) : C(0xDEE2E8), front = dark ? C(0x1D1F24) : C(0xFAFBFC), text = dark ? C(0xECEEF2) : C(0x1C1F26),
      dim = dark ? C(0xA0A6B2) : C(0x4E5563), hover = dark ? C(0xFFFFFF, .07f) : C(0x000000, .06f);
    ComPtr<ID2D1SolidColorBrush> b;
    rt_->BeginDraw();
    rt_->Clear(back);
    rt_->CreateSolidColorBrush(text, &b);
    float w = tabWidth(), W = width();
    if (b) {
        rt_->PushAxisAlignedClip({0, 0, W - kPlus, kHeight}, D2D1_ANTIALIAS_MODE_ALIASED);
        for (int i = 0; i < int(items_.size()); i++) {
            float x = 6 + float(i) * w - scroll_;
            if (x + w < 0 || x > W) continue;
            bool on = i == active_;
            if (on || hot_ == i) {
                b->SetColor(on ? front : hover);
                rt_->FillRoundedRectangle({{x, 6, x + w - 2, on ? kHeight + 10 : kHeight - 4}, 7, 7}, b.Get());
            } else if (i + 1 != active_ && i + 1 != hot_) {
                b->SetColor(hover);
                rt_->FillRectangle({x + w - 2, 13, x + w - 1, kHeight - 9}, b.Get());
            }
            b->SetColor(on ? text : dim);
            rt_->DrawTextW(items_[i].title.c_str(), UINT32(items_[i].title.size()), font_.Get(), {x + 12, 6, x + w - 32, kHeight}, b.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
            if (on || hot_ == i) {
                D2D1_RECT_F r{x + w - 29, 12, x + w - 9, 32};
                if (hot_ == i && hotCross_) b->SetColor(hover), rt_->FillRoundedRectangle({r, 5, 5}, b.Get()), b->SetColor(text);
                rt_->DrawTextW(L"\uE711", 1, icons_.Get(), r, b.Get());
            }
        }
        rt_->PopAxisAlignedClip();
        float px = std::min(6 + w * float(items_.size()) - scroll_, W - kPlus);
        D2D1_RECT_F r{px + 6, 8, px + 34, 34};
        if (hot_ == kNew) b->SetColor(hover), rt_->FillRoundedRectangle({r, 6, 6}, b.Get());
        b->SetColor(text);
        rt_->DrawTextW(L"\uE710", 1, icons_.Get(), r, b.Get());
    }
    if (rt_->EndDraw() == D2DERR_RECREATE_TARGET) rt_.Reset(), redraw();
}

LRESULT CALLBACK TabBar::proc(HWND h, UINT msg, WPARAM w, LPARAM l) {
    if (msg == WM_NCCREATE) {
        auto* t = static_cast<TabBar*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
        t->hwnd_ = h;
        SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(t));
    }
    auto* t = reinterpret_cast<TabBar*>(GetWindowLongPtrW(h, GWLP_USERDATA));
    return t ? t->handle(msg, w, l) : DefWindowProcW(h, msg, w, l);
}

LRESULT TabBar::handle(UINT msg, WPARAM w, LPARAM l) {
    float x = float(GET_X_LPARAM(l)) * 96 / float(GetDpiForWindow(hwnd_));
    bool cross = false;
    switch (msg) {
        case WM_ERASEBKGND: return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            BeginPaint(hwnd_, &ps);
            paint();
            EndPaint(hwnd_, &ps);
            return 0;
        }
        case WM_SIZE: scroll_ = std::clamp(scroll_, 0.0f, maxScroll()), redraw(); return 0;
        case WM_LBUTTONDOWN: case WM_LBUTTONDBLCLK: {
            int i = hit(x, cross);
            if (i == kNew || (i == kNone && msg == WM_LBUTTONDBLCLK)) onNew();
            else if (i >= 0 && cross && (i == active_ || hot_ == i)) onClose(i);
            else if (i >= 0) {
                onSelect(i);
                press_ = i, downX_ = x, dragging_ = false;
                SetCapture(hwnd_);
            }
            return 0;
        }
        case WM_MBUTTONUP:
            if (int i = hit(x, cross); i >= 0) onClose(i);
            return 0;
        case WM_LBUTTONUP:
            if (press_ >= 0) ReleaseCapture();
            return 0;
        case WM_CAPTURECHANGED: press_ = kNone; return 0;
        case WM_MOUSEMOVE: {
            if (!tracking_) {
                TRACKMOUSEEVENT t{sizeof t, TME_LEAVE, hwnd_, 0};
                tracking_ = TrackMouseEvent(&t) != 0;
            }
            if (press_ >= 0) {  // reordenar arrastrando
                if (std::fabs(x - downX_) > 6) dragging_ = true;
                int to = std::clamp(int((x - 6 + scroll_) / tabWidth()), 0, int(items_.size()) - 1);
                if (dragging_ && to != press_) {
                    int from = press_;
                    press_ = to;
                    onMove(from, to);
                }
                return 0;
            }
            int i = hit(x, cross);
            if (i != hot_ || cross != hotCross_) hot_ = i, hotCross_ = cross, redraw();
            return 0;
        }
        case WM_MOUSELEAVE: tracking_ = false, hot_ = kNone, redraw(); return 0;
        case WM_MOUSEWHEEL:
            scroll_ = std::clamp(scroll_ - float(GET_WHEEL_DELTA_WPARAM(w)) * 0.6f, 0.0f, maxScroll());
            redraw();
            return 0;
    }
    return DefWindowProcW(hwnd_, msg, w, l);
}
