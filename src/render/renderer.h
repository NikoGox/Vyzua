// Vyzua - renderizador Direct3D 11, compartido por el visor, la vista previa y las miniaturas.
#pragma once
#include <d3d11.h>
#include <wrl/client.h>

#include <string>
#include <vector>

#include "../core/model.h"

namespace vz {
using Microsoft::WRL::ComPtr;

enum class ColorMode { Original, Mesh, Piece, Studio, Normal, Clay };
constexpr int kColorModes = 6;
enum class Finish { Plastic, Metal, Clear };
enum class WireMode { Solid, Overlay, Only };

struct MeshState {
    uint32_t color = 0xFFFFFFFF;
    bool visible = true;
};

struct Camera {
    V3 target;
    float yaw = 0.62f, pitch = 0.42f, dist = 5, fov = 0.61f;
    void axes(V3& right, V3& up, V3& back) const;
    V3 eye() const;
    // Encuadra exactamente las mallas visibles (o solo 'only').
    void fit(const Model& m, const std::vector<MeshState>& st, float aspect, float margin, int only = -1);
};

struct ViewOptions {
    ColorMode color = ColorMode::Mesh;
    WireMode wire = WireMode::Solid;
    bool grid = false, transparent = false, dark = true;
    int selected = -1;
    float scale = 1;  // escala de DPI
    // Modo Estudio:
    Finish finish = Finish::Plastic;
    uint32_t studioColor = 0xFFF68D4C;  // RGBA8, R en el byte bajo
    bool ownColors = false;             // usa los colores y texturas del modelo
    bool glass() const { return color == ColorMode::Studio && finish == Finish::Clear && wire != WireMode::Only; }
};

struct Rect {
    int x = 0, y = 0, w = 0, h = 0;
};

class Renderer {
public:
    // shared: todas las pestanas usan el mismo dispositivo (solo desde un hilo).
    bool init(bool shared = false);
    void releaseTargets() { rtv_.Reset(), dsv_.Reset(), color_.Reset(), depth_.Reset(); }
    bool upload(const Model& m);
    void clear() { gpu_.clear(), textures_.clear(); }
    void setPieces(const std::vector<std::vector<uint32_t>>& colors);
    bool hasPieces() const { return pieces_; }
    // Dibuja sobre 'dst' (BGRA8). La escena ocupa 'area'.
    bool draw(ID3D11Texture2D* dst, Rect area, const Model* m, const std::vector<MeshState>& st, const Camera& cam, const ViewOptions& o);
    // Dibuja fuera de pantalla y devuelve BGRA8 premultiplicado.
    bool image(int w, int h, const Model& m, const std::vector<MeshState>& st, const Camera& cam, const ViewOptions& o, Bytes& out);
    ID3D11Device* device() const { return dev_.Get(); }
    ID3D11DeviceContext* context() const { return ctx_.Get(); }

private:
    struct Gpu {
        ComPtr<ID3D11Buffer> vb, ib, piece;
        UINT count = 0;
    };
    bool targets(int w, int h);
    ComPtr<ID3D11Device> dev_;
    ComPtr<ID3D11DeviceContext> ctx_;
    ComPtr<ID3D11VertexShader> vs_, vsBack_, vsGrid_;
    ComPtr<ID3D11GeometryShader> gsWire_;
    ComPtr<ID3D11PixelShader> ps_, psWire_, psBack_, psGrid_;
    ComPtr<ID3D11InputLayout> layout_;
    ComPtr<ID3D11Buffer> cbFrame_, cbObject_;
    ComPtr<ID3D11RasterizerState> raster_;
    ComPtr<ID3D11DepthStencilState> depthOn_, depthRead_, depthOff_;
    ComPtr<ID3D11BlendState> opaque_, alpha_, coverage_, multiply_, noColor_;
    ComPtr<ID3D11SamplerState> sampler_;
    ComPtr<ID3D11Texture2D> color_, depth_;
    ComPtr<ID3D11RenderTargetView> rtv_;
    ComPtr<ID3D11DepthStencilView> dsv_;
    int w_ = 0, h_ = 0;
    UINT samples_ = 4;
    bool pieces_ = false;
    std::vector<Gpu> gpu_;
    std::vector<ComPtr<ID3D11ShaderResourceView>> textures_;
};

std::vector<MeshState> defaultStates(const Model& m);
bool savePng(const std::wstring& path, int w, int h, const Bytes& bgra);

}  // namespace vz
