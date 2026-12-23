// Vyzua - tira de pestanas de la ventana principal.
#pragma once
#include <windows.h>
#include <d2d1.h>
#include <dwrite.h>
#include <wrl/client.h>

#include <functional>
#include <string>
#include <vector>

class TabBar {
public:
    struct Item {
        std::wstring title, path;
    };
    bool create(HWND parent);
    HWND hwnd() const { return hwnd_; }
    int height() const;
    void set(std::vector<Item> items, int active);
    void redraw() { InvalidateRect(hwnd_, nullptr, FALSE); }
    std::function<void(int)> onSelect, onClose;
    std::function<void(int, int)> onMove;
    std::function<void()> onNew;

private:
    static constexpr int kNone = -1, kNew = -2;
    static LRESULT CALLBACK proc(HWND, UINT, WPARAM, LPARAM);
    LRESULT handle(UINT, WPARAM, LPARAM);
    void paint();
    float width() const;     // ancho util en DIP
    float tabWidth() const;
    float maxScroll() const;
    int hit(float x, bool& cross) const;

    HWND hwnd_ = nullptr;
    std::vector<Item> items_;
    int active_ = 0, hot_ = kNone, press_ = kNone;
    bool hotCross_ = false, tracking_ = false, dragging_ = false;
    float scroll_ = 0, downX_ = 0;
    Microsoft::WRL::ComPtr<ID2D1Factory> d2d_;
    Microsoft::WRL::ComPtr<ID2D1HwndRenderTarget> rt_;
    Microsoft::WRL::ComPtr<IDWriteFactory> dw_;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> font_, icons_;
};
