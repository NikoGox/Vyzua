// Vyzua - explorador de carpetas acoplado bajo la lista de mallas.
#pragma once
#include <windows.h>
#include <d2d1.h>
#include <dwrite.h>
#include <wrl/client.h>

#include <functional>
#include <memory>
#include <string>
#include <vector>

class Browser {
public:
    bool create(HWND parent);
    HWND hwnd() const { return hwnd_; }
    void show(bool on);
    bool visible() const { return on_; }
    void start(const std::wstring& folder);   // carpeta inicial si no se abre ningun modelo
    void follow(const std::wstring& path);    // modelo en pantalla: lo resalta y muestra su carpeta
    void refresh();                           // vuelve a leer la carpeta (al volver a la ventana)
    void refreshTheme();
    bool key(const MSG& m);                   // direccion (Intro, Esc) y Alt+flechas
    const std::wstring& folder() const { return folder_; }
    std::function<void(const std::wstring&, bool newTab)> onOpen;
    std::function<void()> onLeave;            // devolver el foco al visor

private:
    struct Entry {
        std::wstring name, path;
        bool dir = false;
        uint64_t size = 0, time = 0;
        int state = 0;  // miniatura: 0 pendiente, 1 lista, 2 no disponible
        int px = 0;
        std::vector<uint8_t> pixels;
        Microsoft::WRL::ComPtr<ID2D1Bitmap> bitmap;
    };
    struct Listing;
    struct Thumb;
    struct Queue;
    enum { New = -1, Refresh = -2 };          // o el indice del historial al que se va
    enum { None = -1, Back = -2, Forward = -3, Up = -4 };

    static LRESULT CALLBACK proc(HWND, UINT, WPARAM, LPARAM);
    static void listFolder(Listing& j);
    static void thumbWorker(std::shared_ptr<Queue> q);
    LRESULT handle(UINT, WPARAM, LPARAM);
    void go(const std::wstring& path, int how);
    void command(int id);
    bool enabled(int id) const;
    void listed(Listing& j);
    void paint();
    void place();
    void showAddress();
    void scrollAddress();
    void menu(int i);
    int hit(float x, float y) const;
    float rowHeight(const Entry& e) const { return e.dir ? 32.f : 76.f; }
    float rowTop(int i) const;
    float room() const;
    float maxScroll() const;
    void reveal();
    float scale() const { return float(GetDpiForWindow(hwnd_)) / 96; }
    void redraw() { InvalidateRect(hwnd_, nullptr, FALSE); }

    HWND hwnd_ = nullptr, edit_ = nullptr;
    HFONT font_ = nullptr;
    HBRUSH field_ = nullptr;
    bool on_ = true, dark_ = true, tracking_ = false, seen_ = false;
    std::wstring folder_, current_, note_;    // folder_ vacia = "Este equipo"
    std::vector<Entry> items_;
    std::vector<std::wstring> history_;
    int at_ = -1, request_ = 0, pending_ = 0;
    int hot_ = None, press_ = None;
    bool pressCtrl_ = false;
    POINT down_{};
    float scroll_ = 0;
    std::shared_ptr<Queue> queue_;
    Microsoft::WRL::ComPtr<ID2D1Factory> d2d_;
    Microsoft::WRL::ComPtr<ID2D1HwndRenderTarget> rt_;
    Microsoft::WRL::ComPtr<IDWriteFactory> dw_;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> text_, bold_, small_, name_, icons_, center_;
};
