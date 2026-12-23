#include "renderer.h"

#include <wincodec.h>

#include <algorithm>
#include <cfloat>

// Generados por CMake a partir de shaders.hlsl
#include "psBack.h"
#include "psGrid.h"
#include "psMain.h"
#include "psWire.h"
#include "gsWire.h"
#include "vsBack.h"
#include "vsGrid.h"
#include "vsMain.h"

namespace vz {
namespace {

struct FrameCB {
    float viewProj[16];
    float eye[4], right[4], up[4], back[4];
    float bgTop[4], bgBottom[4];
    float grid[4], gridColor[4], area[4], view[4];
};
struct ObjectCB {
    float color[4];
    int mode, useTexture, useAlpha, wire;
    float highlight;
    int material, layer;
    float pad;
};

void put(float* d, V3 v, float w = 0) { d[0] = v.x, d[1] = v.y, d[2] = v.z, d[3] = w; }
void unpack(uint32_t c, float* d) {
    for (int i = 0; i < 4; i++) d[i] = float(c >> (i * 8) & 255) / 255.0f;
}

}  // namespace

// ---------------------------------------------------------------- camara

void Camera::axes(V3& right, V3& up, V3& back) const {
    float cy = cosf(yaw), sy = sinf(yaw), cp = cosf(pitch), sp = sinf(pitch);
    back = {cp * sy, sp, cp * cy};
    right = {cy, 0, -sy};
    up = cross(back, right);
}
V3 Camera::eye() const {
    V3 r, u, b;
    axes(r, u, b);
    return target + b * dist;
}
void Camera::fit(const Model& m, const std::vector<MeshState>& st, float aspect, float margin, int only) {
    V3 r, u, b;
    axes(r, u, b);
    float ty = tanf(fov / 2), tx = ty * aspect;
    // Para cada plano lateral del campo de vision: distancia minima que deja dentro todos los vertices.
    float px = -FLT_MAX, nx = -FLT_MAX, py = -FLT_MAX, ny = -FLT_MAX, zmax = -FLT_MAX;
    V3 c = (m.mn + m.mx) * 0.5f;
    for (size_t k = 0; k < m.meshes.size(); k++) {
        if (only >= 0 ? int(k) != only : !(k < st.size() && st[k].visible)) continue;
        auto& me = m.meshes[k];
        size_t step = std::max<size_t>(1, me.idx.size() / 600000);
        for (size_t i = 0; i < me.idx.size(); i += step) {
            V3 p = me.verts[me.idx[i]].p - c;
            float x = dot(p, r), y = dot(p, u), z = dot(p, b);
            px = std::max(px, x / tx + z), nx = std::max(nx, -x / tx + z);
            py = std::max(py, y / ty + z), ny = std::max(ny, -y / ty + z);
            zmax = std::max(zmax, z);
        }
    }
    if (px == -FLT_MAX) return;
    V3 center = c + r * (tx * (px - nx) / 2) + u * (ty * (py - ny) / 2);
    float d = std::max((px + nx) / 2, (py + ny) / 2);  // distancia desde el plano de 'c'
    float size = length(m.mx - m.mn);
    d = std::max(d, zmax + size * 1e-4f);
    // Gira alrededor del centro de lo visible, no del plano de encuadre.
    target = center;
    dist = std::max(d * (1 + margin), size * 1e-4f + 1e-6f);
}

std::vector<MeshState> defaultStates(const Model& m) {
    std::vector<MeshState> s(m.meshes.size());
    for (size_t i = 0; i < s.size(); i++) s[i].color = paletteColor(i);
    return s;
}

// ---------------------------------------------------------------- dispositivo

bool Renderer::init(bool shared) {
    *this = Renderer();
    const D3D_FEATURE_LEVEL fl[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
    HRESULT hr = E_FAIL;
    static ComPtr<ID3D11Device> common;
    if (shared && common && common->GetDeviceRemovedReason() == S_OK) {
        dev_ = common;
        dev_->GetImmediateContext(&ctx_);
        hr = S_OK;
    }
    for (auto type : {D3D_DRIVER_TYPE_HARDWARE, D3D_DRIVER_TYPE_WARP}) {
        if (dev_) break;
        hr = D3D11CreateDevice(nullptr, type, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, fl, 2, D3D11_SDK_VERSION,
                               dev_.ReleaseAndGetAddressOf(), nullptr, ctx_.ReleaseAndGetAddressOf());
        if (SUCCEEDED(hr)) break;
    }
    if (FAILED(hr)) return false;
    if (shared) common = dev_;

    const D3D11_INPUT_ELEMENT_DESC il[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"COLOR", 0, DXGI_FORMAT_R8G8B8A8_UNORM, 0, 32, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"COLOR", 1, DXGI_FORMAT_R8G8B8A8_UNORM, 1, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
    };
    static_assert(sizeof(Vertex) == 36, "el layout de entrada depende de esto");
    bool ok = SUCCEEDED(dev_->CreateVertexShader(g_vsMain, sizeof g_vsMain, nullptr, &vs_)) &&
              SUCCEEDED(dev_->CreateInputLayout(il, 5, g_vsMain, sizeof g_vsMain, &layout_)) &&
              SUCCEEDED(dev_->CreateVertexShader(g_vsBack, sizeof g_vsBack, nullptr, &vsBack_)) &&
              SUCCEEDED(dev_->CreateVertexShader(g_vsGrid, sizeof g_vsGrid, nullptr, &vsGrid_)) &&
              SUCCEEDED(dev_->CreateGeometryShader(g_gsWire, sizeof g_gsWire, nullptr, &gsWire_)) &&
              SUCCEEDED(dev_->CreatePixelShader(g_psMain, sizeof g_psMain, nullptr, &ps_)) &&
              SUCCEEDED(dev_->CreatePixelShader(g_psWire, sizeof g_psWire, nullptr, &psWire_)) &&
              SUCCEEDED(dev_->CreatePixelShader(g_psBack, sizeof g_psBack, nullptr, &psBack_)) &&
              SUCCEEDED(dev_->CreatePixelShader(g_psGrid, sizeof g_psGrid, nullptr, &psGrid_));
    auto cb = [&](UINT size, ComPtr<ID3D11Buffer>& b) {
        CD3D11_BUFFER_DESC d(size, D3D11_BIND_CONSTANT_BUFFER);
        return SUCCEEDED(dev_->CreateBuffer(&d, nullptr, &b));
    };
    ok = ok && cb(sizeof(FrameCB), cbFrame_) && cb(sizeof(ObjectCB), cbObject_);

    CD3D11_RASTERIZER_DESC rs(D3D11_DEFAULT);
    rs.CullMode = D3D11_CULL_NONE;
    rs.MultisampleEnable = TRUE;
    ok = ok && SUCCEEDED(dev_->CreateRasterizerState(&rs, &raster_));
    CD3D11_DEPTH_STENCIL_DESC ds(D3D11_DEFAULT);
    ds.DepthFunc = D3D11_COMPARISON_LESS_EQUAL;
    ok = ok && SUCCEEDED(dev_->CreateDepthStencilState(&ds, &depthOn_));
    ds.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
    ok = ok && SUCCEEDED(dev_->CreateDepthStencilState(&ds, &depthRead_));
    ds.DepthEnable = FALSE;
    ok = ok && SUCCEEDED(dev_->CreateDepthStencilState(&ds, &depthOff_));
    CD3D11_BLEND_DESC bl(D3D11_DEFAULT);
    ok = ok && SUCCEEDED(dev_->CreateBlendState(&bl, &opaque_));
    bl.AlphaToCoverageEnable = TRUE;
    ok = ok && SUCCEEDED(dev_->CreateBlendState(&bl, &coverage_));
    bl.AlphaToCoverageEnable = FALSE;
    auto& rt = bl.RenderTarget[0];
    rt.BlendEnable = TRUE;
    rt.SrcBlend = rt.SrcBlendAlpha = D3D11_BLEND_ONE;
    rt.DestBlend = rt.DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
    ok = ok && SUCCEEDED(dev_->CreateBlendState(&bl, &alpha_));
    rt.SrcBlend = rt.SrcBlendAlpha = D3D11_BLEND_ZERO;
    rt.DestBlend = D3D11_BLEND_SRC_COLOR;
    rt.DestBlendAlpha = D3D11_BLEND_ONE;
    ok = ok && SUCCEEDED(dev_->CreateBlendState(&bl, &multiply_));
    rt.RenderTargetWriteMask = 0;
    ok = ok && SUCCEEDED(dev_->CreateBlendState(&bl, &noColor_));
    CD3D11_SAMPLER_DESC sd(D3D11_DEFAULT);
    sd.Filter = D3D11_FILTER_ANISOTROPIC;
    sd.MaxAnisotropy = 8;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
    ok = ok && SUCCEEDED(dev_->CreateSamplerState(&sd, &sampler_));
    UINT q = 0;
    dev_->CheckMultisampleQualityLevels(DXGI_FORMAT_B8G8R8A8_UNORM, 4, &q);
    samples_ = q ? 4 : 1;
    return ok;
}

bool Renderer::upload(const Model& m) {
    clear();
    pieces_ = false;
    gpu_.resize(m.meshes.size());
    for (size_t i = 0; i < gpu_.size(); i++) {
        auto& me = m.meshes[i];
        size_t vs = me.verts.size() * sizeof(Vertex), is = me.idx.size() * 4;
        if (vs > UINT32_MAX || is > UINT32_MAX) return false;
        CD3D11_BUFFER_DESC vd(UINT(vs), D3D11_BIND_VERTEX_BUFFER, D3D11_USAGE_IMMUTABLE), id(UINT(is), D3D11_BIND_INDEX_BUFFER, D3D11_USAGE_IMMUTABLE);
        D3D11_SUBRESOURCE_DATA v{me.verts.data()}, x{me.idx.data()};
        if (FAILED(dev_->CreateBuffer(&vd, &v, &gpu_[i].vb)) || FAILED(dev_->CreateBuffer(&id, &x, &gpu_[i].ib))) return false;
        gpu_[i].count = UINT(me.idx.size());
    }
    textures_.resize(m.images.size());
    for (size_t i = 0; i < textures_.size(); i++) {
        auto& im = m.images[i];
        if (im.rgba.empty()) continue;
        CD3D11_TEXTURE2D_DESC d(DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, UINT(im.w), UINT(im.h), 1, 0,
                                D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET);
        d.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
        ComPtr<ID3D11Texture2D> t;
        if (FAILED(dev_->CreateTexture2D(&d, nullptr, &t))) continue;
        ctx_->UpdateSubresource(t.Get(), 0, nullptr, im.rgba.data(), UINT(im.w) * 4, 0);
        if (SUCCEEDED(dev_->CreateShaderResourceView(t.Get(), nullptr, &textures_[i]))) ctx_->GenerateMips(textures_[i].Get());
    }
    return true;
}

void Renderer::setPieces(const std::vector<std::vector<uint32_t>>& colors) {
    for (size_t i = 0; i < gpu_.size() && i < colors.size(); i++) {
        CD3D11_BUFFER_DESC d(UINT(colors[i].size() * 4), D3D11_BIND_VERTEX_BUFFER, D3D11_USAGE_IMMUTABLE);
        D3D11_SUBRESOURCE_DATA s{colors[i].data()};
        dev_->CreateBuffer(&d, &s, gpu_[i].piece.ReleaseAndGetAddressOf());
    }
    pieces_ = true;
}

bool Renderer::targets(int w, int h) {
    if (w == w_ && h == h_ && rtv_ && dsv_) return true;
    rtv_.Reset(), dsv_.Reset(), color_.Reset(), depth_.Reset();
    CD3D11_TEXTURE2D_DESC c(DXGI_FORMAT_B8G8R8A8_UNORM, UINT(w), UINT(h), 1, 1, D3D11_BIND_RENDER_TARGET, D3D11_USAGE_DEFAULT, 0, samples_);
    CD3D11_TEXTURE2D_DESC d(DXGI_FORMAT_D32_FLOAT, UINT(w), UINT(h), 1, 1, D3D11_BIND_DEPTH_STENCIL, D3D11_USAGE_DEFAULT, 0, samples_);
    if (FAILED(dev_->CreateTexture2D(&c, nullptr, &color_)) || FAILED(dev_->CreateTexture2D(&d, nullptr, &depth_)) ||
        FAILED(dev_->CreateRenderTargetView(color_.Get(), nullptr, &rtv_)) || FAILED(dev_->CreateDepthStencilView(depth_.Get(), nullptr, &dsv_)))
        return false;
    w_ = w, h_ = h;
    return true;
}

bool Renderer::draw(ID3D11Texture2D* dst, Rect area, const Model* m, const std::vector<MeshState>& st, const Camera& cam, const ViewOptions& o) {
    D3D11_TEXTURE2D_DESC td;
    dst->GetDesc(&td);
    if (!targets(int(td.Width), int(td.Height)) || area.w < 1 || area.h < 1) return false;

    // --- constantes del fotograma ---
    FrameCB f{};
    V3 r, u, b, e = cam.eye();
    cam.axes(r, u, b);
    float radius = m ? length(m->mx - m->mn) / 2 : 1;
    V3 center = m ? (m->mn + m->mx) * 0.5f : V3{};
    float toCenter = dot(e - center, b), gridR = o.grid ? radius * 8 : 0;
    const bool studio = o.color == ColorMode::Studio, glass = o.glass();
    const float floorY = m ? m->mn.y - radius * 0.002f : 0;
    const bool mirror = m && studio && !o.transparent && e.y > floorY;
    if (mirror) gridR = std::max(gridR, radius * 3.2f);
    float zf = std::max(toCenter + std::max(radius, gridR) * 1.05f, cam.dist * 0.01f + 1e-6f);
    float zn = std::max(toCenter - std::max(radius, gridR) * 1.05f, std::min(cam.dist * 0.01f, zf * 0.001f) + zf * 1e-5f);
    if (zn >= zf) zn = zf * 0.5f;
    float ys = 1 / tanf(cam.fov / 2), xs = ys * float(area.h) / float(area.w), q = zf / (zn - zf);
    float* vp = f.viewProj;
    auto row = [&](int i, V3 v, float w) { put(vp + i * 4, v, w); };
    row(0, r * xs, -dot(r, e) * xs);
    row(1, u * ys, -dot(u, e) * ys);
    row(2, b * q, -dot(b, e) * q + zn * q);
    row(3, b * -1.0f, dot(b, e));
    put(f.eye, e), put(f.right, r), put(f.up, u), put(f.back, b);
    if (studio && o.dark) put(f.bgTop, {0.40f, 0.41f, 0.43f}, 1), put(f.bgBottom, {0.13f, 0.135f, 0.145f}, 1), put(f.gridColor, {0.75f, 0.78f, 0.82f}, 0.45f);
    else if (o.dark) put(f.bgTop, {0.185f, 0.195f, 0.215f}, 1), put(f.bgBottom, {0.095f, 0.10f, 0.112f}, 1), put(f.gridColor, {0.62f, 0.66f, 0.72f}, 0.55f);
    else put(f.bgTop, {0.975f, 0.98f, 0.985f}, 1), put(f.bgBottom, {0.84f, 0.86f, 0.885f}, 1), put(f.gridColor, {0.25f, 0.29f, 0.35f}, 0.55f);
    if (m) put(f.grid, {center.x, floorY, center.z}, std::max(o.grid ? radius * 8 : 0, 1e-6f));
    put(f.area, {float(area.x), float(area.y), std::max(radius, 1e-6f)});
    f.view[0] = float(area.w), f.view[1] = float(area.h), f.view[2] = std::max(1.0f, o.scale);
    f.view[3] = powf(10, floorf(log10f(std::max(radius, 1e-6f) * 0.7f)));
    ctx_->UpdateSubresource(cbFrame_.Get(), 0, nullptr, &f, 0, 0);

    // --- estado comun ---
    auto* c = ctx_.Get();
    const float zero[4] = {};
    c->ClearRenderTargetView(rtv_.Get(), zero);
    c->ClearDepthStencilView(dsv_.Get(), D3D11_CLEAR_DEPTH, 1, 0);
    c->OMSetRenderTargets(1, rtv_.GetAddressOf(), dsv_.Get());
    CD3D11_VIEWPORT v(float(area.x), float(area.y), float(area.w), float(area.h));
    c->RSSetViewports(1, &v);
    c->RSSetState(raster_.Get());
    ID3D11Buffer* cbs[] = {cbFrame_.Get(), cbObject_.Get()};
    c->VSSetConstantBuffers(0, 2, cbs);
    c->GSSetConstantBuffers(0, 2, cbs);
    c->PSSetConstantBuffers(0, 2, cbs);
    c->PSSetSamplers(0, 1, sampler_.GetAddressOf());
    c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    c->GSSetShader(nullptr, nullptr, 0);

    if (!o.transparent) {
        c->IASetInputLayout(nullptr);
        c->OMSetDepthStencilState(depthOff_.Get(), 0);
        c->OMSetBlendState(opaque_.Get(), nullptr, ~0u);
        c->VSSetShader(vsBack_.Get(), nullptr, 0);
        c->PSSetShader(psBack_.Get(), nullptr, 0);
        c->Draw(3, 0);
    }
    if (m) {
        const bool wired = o.wire != WireMode::Solid;
        ID3D11PixelShader* normal = wired ? psWire_.Get() : ps_.Get();
        enum { Any = -1, Solid = 0, Blended = 1 };
        auto meshes = [&](int which, ID3D11PixelShader* ps, bool edges, ID3D11DepthStencilState* depth, ID3D11BlendState* blend, int layer) {
            c->IASetInputLayout(layout_.Get());
            c->VSSetShader(vs_.Get(), nullptr, 0);
            c->GSSetShader(edges ? gsWire_.Get() : nullptr, nullptr, 0);
            c->PSSetShader(ps, nullptr, 0);
            c->OMSetDepthStencilState(depth, 0);
            c->OMSetBlendState(blend, nullptr, ~0u);
            for (size_t i = 0; i < gpu_.size() && i < st.size(); i++) {
                if (!st[i].visible) continue;
                auto& me = m->meshes[i];
                const Material* mt = me.material >= 0 ? &m->materials[me.material] : nullptr;
                bool blended = o.color == ColorMode::Original && mt && mt->blend && o.wire != WireMode::Only;
                if (which != Any && blended != (which == Blended)) continue;
                ObjectCB k{};
                k.wire = int(o.wire);
                k.highlight = int(i) == o.selected ? 1.0f : 0.0f;
                k.material = int(o.finish);
                k.layer = layer;
                ID3D11ShaderResourceView* srv = nullptr;
                auto fromFile = [&] {
                    if (mt) std::copy(mt->color, mt->color + 4, k.color);
                    else unpack(me.hasColor ? 0xFFFFFFFF : 0xFFCFCBC8, k.color);
                    if (mt && mt->image >= 0) srv = textures_[mt->image].Get();
                    k.useTexture = srv != nullptr;
                    k.useAlpha = mt ? (mt->blend ? 2 : mt->mask ? 1 : 0) : 0;
                };
                switch (o.color) {
                    case ColorMode::Original: fromFile(); break;
                    case ColorMode::Mesh: k.mode = 1, unpack(st[i].color, k.color); break;
                    case ColorMode::Piece: k.mode = gpu_[i].piece ? 2 : 1, unpack(st[i].color, k.color); break;
                    case ColorMode::Normal: k.mode = 3; break;
                    case ColorMode::Clay: k.mode = 1, unpack(0xFFCFCBC8, k.color); break;
                    case ColorMode::Studio:
                        if (o.ownColors) k.mode = 6, fromFile();
                        else k.mode = 5, unpack(o.studioColor, k.color);
                        break;
                }
                c->UpdateSubresource(cbObject_.Get(), 0, nullptr, &k, 0, 0);
                c->PSSetShaderResources(0, 1, &srv);
                ID3D11Buffer* vb[] = {gpu_[i].vb.Get(), gpu_[i].piece.Get()};
                UINT stride[] = {sizeof(Vertex), 4}, off[] = {0, 0};
                c->IASetVertexBuffers(0, 2, vb, stride, off);
                c->IASetIndexBuffer(gpu_[i].ib.Get(), DXGI_FORMAT_R32_UINT, 0);
                c->DrawIndexed(gpu_[i].count, 0, 0);
            }
            c->GSSetShader(nullptr, nullptr, 0);
        };
        auto drawGrid = [&] {
            if (!o.grid || o.transparent) return;
            c->IASetInputLayout(nullptr);
            c->VSSetShader(vsGrid_.Get(), nullptr, 0);
            c->PSSetShader(psGrid_.Get(), nullptr, 0);
            c->OMSetDepthStencilState(depthRead_.Get(), 0);
            c->OMSetBlendState(alpha_.Get(), nullptr, ~0u);
            c->Draw(6, 0);
        };
        // El reflejo queda bajo el suelo, asi que nunca tapa al modelo.
        if (mirror && o.wire != WireMode::Only) {
            meshes(Any, ps_.Get(), false, depthOn_.Get(), opaque_.Get(), 2);
            c->ClearDepthStencilView(dsv_.Get(), D3D11_CLEAR_DEPTH, 1, 0);
        }
        if (glass) {
            drawGrid();
            meshes(Any, ps_.Get(), false, depthOff_.Get(), multiply_.Get(), 1);      // tinte de todas las capas
            meshes(Any, ps_.Get(), false, depthOn_.Get(), noColor_.Get(), 0);        // superficie mas cercana
            meshes(Any, normal, wired, depthRead_.Get(), alpha_.Get(), 0);           // sus reflejos
        } else {
            meshes(Solid, normal, wired, depthOn_.Get(), o.wire == WireMode::Only ? coverage_.Get() : opaque_.Get(), 0);
            drawGrid();
            meshes(Blended, normal, wired, depthRead_.Get(), alpha_.Get(), 0);
        }
    }
    c->OMSetRenderTargets(0, nullptr, nullptr);
    if (samples_ > 1) c->ResolveSubresource(dst, 0, color_.Get(), 0, DXGI_FORMAT_B8G8R8A8_UNORM);
    else c->CopyResource(dst, color_.Get());
    return true;
}

bool Renderer::image(int w, int h, const Model& m, const std::vector<MeshState>& st, const Camera& cam, const ViewOptions& o, Bytes& out) {
    CD3D11_TEXTURE2D_DESC d(DXGI_FORMAT_B8G8R8A8_UNORM, UINT(w), UINT(h), 1, 1, D3D11_BIND_RENDER_TARGET);
    ComPtr<ID3D11Texture2D> t, s;
    if (FAILED(dev_->CreateTexture2D(&d, nullptr, &t))) return false;
    d.BindFlags = 0, d.Usage = D3D11_USAGE_STAGING, d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    if (FAILED(dev_->CreateTexture2D(&d, nullptr, &s)) || !draw(t.Get(), {0, 0, w, h}, &m, st, cam, o)) return false;
    ctx_->CopyResource(s.Get(), t.Get());
    D3D11_MAPPED_SUBRESOURCE ms;
    if (FAILED(ctx_->Map(s.Get(), 0, D3D11_MAP_READ, 0, &ms))) return false;
    out.resize(size_t(w) * h * 4);
    for (int y = 0; y < h; y++) memcpy(&out[size_t(y) * w * 4], static_cast<uint8_t*>(ms.pData) + size_t(y) * ms.RowPitch, size_t(w) * 4);
    ctx_->Unmap(s.Get(), 0);
    return true;
}

bool savePng(const std::wstring& path, int w, int h, const Bytes& bgra) {
    ComPtr<IWICImagingFactory> f;
    ComPtr<IWICStream> st;
    ComPtr<IWICBitmapEncoder> en;
    ComPtr<IWICBitmapFrameEncode> fr;
    ComPtr<IWICBitmap> bm;
    ComPtr<IWICFormatConverter> cv;
    WICPixelFormatGUID pf = GUID_WICPixelFormat32bppBGRA;
    return SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f))) &&
           SUCCEEDED(f->CreateStream(&st)) && SUCCEEDED(st->InitializeFromFilename(path.c_str(), GENERIC_WRITE)) &&
           SUCCEEDED(f->CreateEncoder(GUID_ContainerFormatPng, nullptr, &en)) && SUCCEEDED(en->Initialize(st.Get(), WICBitmapEncoderNoCache)) &&
           SUCCEEDED(en->CreateNewFrame(&fr, nullptr)) && SUCCEEDED(fr->Initialize(nullptr)) && SUCCEEDED(fr->SetSize(UINT(w), UINT(h))) &&
           SUCCEEDED(fr->SetPixelFormat(&pf)) &&
           SUCCEEDED(f->CreateBitmapFromMemory(UINT(w), UINT(h), GUID_WICPixelFormat32bppPBGRA, UINT(w) * 4, UINT(bgra.size()),
                                               const_cast<BYTE*>(bgra.data()), &bm)) &&
           SUCCEEDED(f->CreateFormatConverter(&cv)) &&
           SUCCEEDED(cv->Initialize(bm.Get(), pf, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom)) &&
           SUCCEEDED(fr->WriteSource(cv.Get(), nullptr)) && SUCCEEDED(fr->Commit()) && SUCCEEDED(en->Commit());
}

}  // namespace vz
