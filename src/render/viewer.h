// Vyzua - control de visualizacion interactivo (ventana hija).
// Lo usan tanto la aplicacion como el panel de vista previa del Explorador.
#pragma once
#include <windows.h>
#include <d2d1.h>
#include <dwrite.h>
#include <dxgi1_2.h>
#include <objidl.h>

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "renderer.h"

namespace vz {

struct LoadJob;  // carga en segundo plano

// Elige el modo de color mas util para el modelo; rellena 'pieces' si conviene ese modo.
ColorMode bestColorMode(const Model& m, std::vector<std::vector<uint32_t>>& pieces);
bool systemDarkTheme();

class Viewer {
public:
    // embedded = panel de vista previa: controles reducidos, sin lista de mallas.
    static Viewer* create(HWND parent, RECT rc, bool embedded);
    HWND hwnd() const { return hwnd_; }
    void open(const std::wstring& path);
    void refreshTheme();
    const std::wstring& path() const { return path_; }
    void openDialog();
    std::function<void(const std::wstring&)> onPath;                   // cambia el archivo mostrado
    std::function<void(const std::vector<std::wstring>&)> onOpen;      // el usuario pide abrir archivos
    std::function<void()> onFolder;                                    // mostrar u ocultar el explorador
    void setFolder(bool on) { folder_ = on, redraw(); }
    RECT folderRect() const;                                           // hueco del explorador, bajo la lista de mallas
    // Ancho de la columna (DIP) y parte de arriba para las mallas (por mil); comun a todas las pestanas.
    static void setWalls(int column, int split);
    static void walls(int& column, int& split);
    std::function<void()> onLayout;                                    // ese hueco ha cambiado

private:
    enum Id { None, Open, Color0, Wire0 = Color0 + kColorModes, Grid = Wire0 + 3, Fit, Shot, Panel, Folder, CycleColor, CycleWire, ShowAll, DragOut, Finish0, OwnColors = Finish0 + 3, Swatch0, Picker = Swatch0 + 8 };
    struct Button {
        int id;
        D2D1_RECT_F r;
        const wchar_t* icon;
        std::wstring text;
        bool active;
        const wchar_t* tip;
    };
    struct Theme;

    explicit Viewer(bool embedded) : embedded_(embedded) {}
    static LRESULT CALLBACK proc(HWND, UINT, WPARAM, LPARAM);
    LRESULT handle(UINT, WPARAM, LPARAM);
    bool device();
    void paint();
    void drawUi(float w, float h);
    void layout(float w, float h);
    void text(const std::wstring& s, D2D1_RECT_F r, IDWriteTextFormat* f, D2D1_COLOR_F c, int align = 0);
    void fill(D2D1_RECT_F r, float radius, D2D1_COLOR_F c);
    float measure(const std::wstring& s, IDWriteTextFormat* f);
    void loaded();
    void command(int id);
    void setColor(ColorMode m);
    void fit(int only = -1);
    void click(float x, float y, bool twice);
    int pick(float x, float y) const;
    int rowAt(float x, float y) const;
    void chooseColor(int mesh);
    void rowMenu(int mesh);
    void drawStudio(const Theme& t);
    void pickAt(float x, float y);
    void setStudioColor(uint32_t c);
    void dragFile();
    void saveImage();
    void step(int dir);
    Rect area() const;
    float column() const;  // mallas y explorador comparten columna
    float panelWidth() const { return !embedded_ && panel_ && model_ ? column() : 0.f; }
    float columnWidth() const { return !embedded_ && folder_ ? column() : panelWidth(); }
    int wallAt(float x, float y) const;  // 0 ninguna, 6 vertical, 7 horizontal (como drag_)
    void dragWall(float x, float y);
    float panelBottom() const;
    float foot() const;
    void drawDragIcon(float x, float y, D2D1_COLOR_F c, D2D1_COLOR_F accent);
    float maxScroll() const;
    void redraw() { InvalidateRect(hwnd_, nullptr, FALSE); }

    HWND hwnd_ = nullptr;
    bool embedded_;
    float scale_ = 1;
    Renderer rd_;
    ComPtr<IDXGISwapChain1> swap_;
    ComPtr<ID2D1Factory> d2d_;
    ComPtr<ID2D1RenderTarget> rt_;
    ComPtr<ID2D1SolidColorBrush> brush_;
    ComPtr<ID2D1Bitmap> logo_;
    ComPtr<IDWriteFactory> dw_;
    ComPtr<IDWriteTextFormat> font_, bold_, small_, icons_, title_;
    int bw_ = 0, bh_ = 0;

    std::shared_ptr<LoadJob> job_;
    std::unique_ptr<Model> model_;
    std::vector<MeshState> states_;
    std::vector<std::vector<uint32_t>> pieces_;
    size_t pieceCount_ = 0;
    std::wstring path_, error_;
    Camera cam_;
    ViewOptions opt_;
    bool userColor_ = false, panel_ = true, folder_ = false;
    RECT folderAt_{};

    std::vector<Button> buttons_;
    int hot_ = None;
    float scroll_ = 0;
    int drag_ = 0;  // 1 orbitar, 2 desplazar, 3 tono y brillo, 4 matiz, 5 sacar el archivo, 6 y 7 paredes
    int hotWall_ = 0;
    float grab_ = 0;
    bool picker_ = false, studioGrid_ = false, baseGrid_ = false;
    float hue_ = 0, sat_ = 0, val_ = 1;
    D2D1_RECT_F svBox_{}, hueBox_{}, studioBar_{};
    bool moved_ = false, tracking_ = false;
    POINT last_{}, down_{};
};

// Logo con nombre (recurso 201 del ejecutable) a px * px, BGRA premultiplicado. Vacio si no esta.
const Bytes& logoPixels(int px);

// El mismo objeto que crea el Explorador al arrastrar un archivo.
HRESULT fileDataObject(const std::wstring& path, IDataObject** out);

}  // namespace vz
