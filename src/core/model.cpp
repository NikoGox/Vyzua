#include "model.h"

#include <windows.h>

#include <algorithm>
#include <cstring>
#include <numeric>

namespace vz {

const wchar_t* const kExtensions[9] = {L".obj", L".stl", L".ply",  L".off", L".glb",
                                       L".gltf", L".fbx", L".3mf", L".dae"};

// ---------------------------------------------------------------- matrices

V3 Mat4::point(V3 p) const {
    return {float(m[0] * p.x + m[1] * p.y + m[2] * p.z + m[3]), float(m[4] * p.x + m[5] * p.y + m[6] * p.z + m[7]),
            float(m[8] * p.x + m[9] * p.y + m[10] * p.z + m[11])};
}
V3 Mat4::dir(V3 p) const {
    return {float(m[0] * p.x + m[1] * p.y + m[2] * p.z), float(m[4] * p.x + m[5] * p.y + m[6] * p.z),
            float(m[8] * p.x + m[9] * p.y + m[10] * p.z)};
}
V3 Mat4::normal(V3 n) const {
    double c0 = m[5] * m[10] - m[6] * m[9], c1 = m[6] * m[8] - m[4] * m[10], c2 = m[4] * m[9] - m[5] * m[8];
    double c3 = m[2] * m[9] - m[1] * m[10], c4 = m[0] * m[10] - m[2] * m[8], c5 = m[1] * m[8] - m[0] * m[9];
    double c6 = m[1] * m[6] - m[2] * m[5], c7 = m[2] * m[4] - m[0] * m[6], c8 = m[0] * m[5] - m[1] * m[4];
    double x = c0 * n.x + c1 * n.y + c2 * n.z, y = c3 * n.x + c4 * n.y + c5 * n.z, z = c6 * n.x + c7 * n.y + c8 * n.z;
    double l = std::sqrt(x * x + y * y + z * z);
    if (l <= 0) return n;
    return {float(x / l), float(y / l), float(z / l)};
}
Mat4 operator*(const Mat4& a, const Mat4& b) {
    Mat4 r;
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++) {
            double s = 0;
            for (int k = 0; k < 4; k++) s += a.m[i * 4 + k] * b.m[k * 4 + j];
            r.m[i * 4 + j] = s;
        }
    return r;
}
Mat4 Mat4::translate(double x, double y, double z) {
    Mat4 r;
    r.m[3] = x, r.m[7] = y, r.m[11] = z;
    return r;
}
Mat4 Mat4::scale(double x, double y, double z) {
    Mat4 r;
    r.m[0] = x, r.m[5] = y, r.m[10] = z;
    return r;
}
Mat4 Mat4::rotate(int axis, double deg) {
    double a = deg * 3.14159265358979323846 / 180, c = std::cos(a), s = std::sin(a);
    Mat4 r;
    int i = (axis + 1) % 3, j = (axis + 2) % 3;
    r.m[i * 4 + i] = c, r.m[i * 4 + j] = -s;
    r.m[j * 4 + i] = s, r.m[j * 4 + j] = c;
    return r;
}
Mat4 Mat4::quat(double x, double y, double z, double w) {
    Mat4 r;
    r.m[0] = 1 - 2 * (y * y + z * z), r.m[1] = 2 * (x * y - z * w), r.m[2] = 2 * (x * z + y * w);
    r.m[4] = 2 * (x * y + z * w), r.m[5] = 1 - 2 * (x * x + z * z), r.m[6] = 2 * (y * z - x * w);
    r.m[8] = 2 * (x * z - y * w), r.m[9] = 2 * (y * z + x * w), r.m[10] = 1 - 2 * (x * x + y * y);
    return r;
}
Mat4 Mat4::inverse() const {
    const double *a = m;
    double c0 = a[5] * a[10] - a[6] * a[9], c1 = a[6] * a[8] - a[4] * a[10], c2 = a[4] * a[9] - a[5] * a[8];
    double det = a[0] * c0 + a[1] * c1 + a[2] * c2;
    if (det == 0) return {};
    double d = 1 / det;
    Mat4 r;
    r.m[0] = c0 * d, r.m[1] = (a[2] * a[9] - a[1] * a[10]) * d, r.m[2] = (a[1] * a[6] - a[2] * a[5]) * d;
    r.m[4] = c1 * d, r.m[5] = (a[0] * a[10] - a[2] * a[8]) * d, r.m[6] = (a[2] * a[4] - a[0] * a[6]) * d;
    r.m[8] = c2 * d, r.m[9] = (a[1] * a[8] - a[0] * a[9]) * d, r.m[10] = (a[0] * a[5] - a[1] * a[4]) * d;
    for (int i = 0; i < 3; i++) r.m[i * 4 + 3] = -(r.m[i * 4] * a[3] + r.m[i * 4 + 1] * a[7] + r.m[i * 4 + 2] * a[11]);
    return r;
}

// ---------------------------------------------------------------- archivos y texto

Bytes readFile(const std::wstring& path) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (h == INVALID_HANDLE_VALUE) throw LoadError("No se pudo abrir el archivo.");
    struct Closer {
        HANDLE h;
        ~Closer() { CloseHandle(h); }
    } closer{h};
    LARGE_INTEGER sz{};
    GetFileSizeEx(h, &sz);
    if (sz.QuadPart > (4ll << 30)) throw LoadError("El archivo es demasiado grande (más de 4 GB).");
    Bytes b(size_t(sz.QuadPart));
    size_t at = 0;
    while (at < b.size()) {
        DWORD got = 0;
        if (!ReadFile(h, b.data() + at, DWORD(std::min<size_t>(b.size() - at, 64u << 20)), &got, nullptr) || !got)
            throw LoadError("Error al leer el archivo.");
        at += got;
    }
    return b;
}
bool fileExists(const std::wstring& p) {
    DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}
std::wstring toWide(std::string_view s) {
    if (s.empty()) return {};
    UINT cp = CP_UTF8;
    int n = MultiByteToWideChar(cp, MB_ERR_INVALID_CHARS, s.data(), int(s.size()), nullptr, 0);
    if (!n) cp = CP_ACP, n = MultiByteToWideChar(cp, 0, s.data(), int(s.size()), nullptr, 0);
    std::wstring w(n, 0);
    MultiByteToWideChar(cp, 0, s.data(), int(s.size()), w.data(), n);
    return w;
}
std::string toUtf8(std::wstring_view s) {
    if (s.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0, nullptr, nullptr);
    std::string r(n, 0);
    WideCharToMultiByte(CP_UTF8, 0, s.data(), int(s.size()), r.data(), n, nullptr, nullptr);
    return r;
}
std::wstring dirOf(const std::wstring& p) {
    size_t i = p.find_last_of(L"\\/");
    return i == std::wstring::npos ? L"" : p.substr(0, i + 1);
}
std::wstring extOf(const std::wstring& p) {
    size_t i = p.find_last_of(L".\\/");
    if (i == std::wstring::npos || p[i] != L'.') return L"";
    std::wstring e = p.substr(i);
    for (auto& c : e) c = wchar_t(towlower(c));
    return e;
}
bool isSupported(const std::wstring& path) {
    std::wstring e = extOf(path);
    for (auto x : kExtensions)
        if (e == x) return true;
    return false;
}

std::wstring findSibling(const std::wstring& dir, std::string rel) {
    while (!rel.empty() && (unsigned char)rel.back() <= ' ') rel.pop_back();
    std::wstring w = toWide(rel);
    std::replace(w.begin(), w.end(), L'/', L'\\');
    if (w.empty()) return {};
    // Las rutas absolutas o de red que vengan DENTRO de un modelo no se siguen: un archivo
    // ajeno podria hacer que el Explorador se conectara a un servidor. Solo vale el nombre.
    bool absolute = w[0] == L'\\' || w.find(L':') != std::wstring::npos;
    if (!absolute && fileExists(dir + w)) return dir + w;
    std::wstring base = w.substr(w.find_last_of(L"\\:") == std::wstring::npos ? 0 : w.find_last_of(L"\\:") + 1);
    if (base.empty()) return {};
    for (auto sub : {L"", L"textures\\", L"texture\\", L"tex\\", L"maps\\", L"..\\textures\\", L"..\\"})
        if (fileExists(dir + sub + base)) return dir + sub + base;
    return {};
}
int addImageFile(Model& m, const std::wstring& dir, const std::string& rel) {
    std::wstring p = findSibling(dir, rel);
    if (p.empty()) return -1;
    for (size_t i = 0; i < m.images.size(); i++)
        if (m.images[i].path == p) return int(i);
    m.images.emplace_back().path = p;
    return int(m.images.size()) - 1;
}
Bytes base64(std::string_view s) {
    Bytes out;
    out.reserve(s.size() * 3 / 4);
    uint32_t acc = 0;
    int bits = 0;
    for (char c : s) {
        int v = c >= 'A' && c <= 'Z'   ? c - 'A'
                : c >= 'a' && c <= 'z' ? c - 'a' + 26
                : c >= '0' && c <= '9' ? c - '0' + 52
                : c == '+' || c == '-' ? 62
                : c == '/' || c == '_' ? 63
                                       : -1;
        if (v < 0) continue;
        acc = acc << 6 | uint32_t(v);
        if ((bits += 6) >= 8) out.push_back(uint8_t(acc >> (bits -= 8)));
    }
    return out;
}
uint32_t packColor(double r, double g, double b, double a) {
    auto q = [](double v) { return uint32_t(std::clamp(v, 0.0, 1.0) * 255 + 0.5); };
    return q(r) | q(g) << 8 | q(b) << 16 | q(a) << 24;
}
double linearToSrgb(double c) {
    c = std::clamp(c, 0.0, 1.0);
    return c <= 0.0031308 ? c * 12.92 : 1.055 * std::pow(c, 1 / 2.4) - 0.055;
}
uint32_t paletteColor(size_t i) {
    static const uint32_t base[] = {0x4C8DF6, 0xF2903D, 0x43B581, 0xE5556E, 0x9B72E8, 0xE8C33C,
                                    0x34B8C9, 0xE377C2, 0x8FBF47, 0xB07A56, 0x6E7FF0, 0xD9694A};
    if (i < 12) {
        uint32_t c = base[i];
        return 0xFF000000 | (c >> 16 & 255) | (c & 0xFF00) | (c & 255) << 16;
    }
    double h = std::fmod(double(i) * 0.61803398875, 1.0) * 6, s = 0.5 + 0.12 * double(i % 3), v = 0.92 - 0.1 * double(i / 3 % 3);
    auto f = [&](double n) {
        double k = std::fmod(n + h, 6.0);
        return v - v * s * std::max(0.0, std::min({k, 4 - k, 1.0}));
    };
    return packColor(f(5), f(3), f(1));
}

// ---------------------------------------------------------------- geometria

void triangulate(const V3* p, int n, std::vector<int>& out) {
    out.clear();
    if (n < 3) return;
    if (n == 3) {
        out = {0, 1, 2};
        return;
    }
    V3 nrm;
    for (int i = 0; i < n; i++) nrm = nrm + cross(p[i] - p[0], p[(i + 1) % n] - p[0]);
    float ax = std::fabs(nrm.x), ay = std::fabs(nrm.y), az = std::fabs(nrm.z);
    struct P2 {
        double x, y;
    };
    std::vector<P2> q(n);
    for (int i = 0; i < n; i++) {
        if (ax >= ay && ax >= az) q[i] = {nrm.x > 0 ? p[i].y : -p[i].y, p[i].z};
        else if (ay >= az) q[i] = {nrm.y > 0 ? p[i].z : -p[i].z, p[i].x};
        else q[i] = {nrm.z > 0 ? p[i].x : -p[i].x, p[i].y};
    }
    auto area = [&](int a, int b, int c) {
        return (q[b].x - q[a].x) * (q[c].y - q[a].y) - (q[b].y - q[a].y) * (q[c].x - q[a].x);
    };
    bool convex = true;
    for (int i = 0; i < n && convex; i++) convex = area(i, (i + 1) % n, (i + 2) % n) >= 0;
    if (convex || n > 2000) {
        for (int i = 1; i + 1 < n; i++) out.insert(out.end(), {0, i, i + 1});
        return;
    }
    std::vector<int> v(n);
    std::iota(v.begin(), v.end(), 0);
    while (v.size() > 3) {
        size_t m = v.size(), ear = m;
        for (size_t i = 0; i < m && ear == m; i++) {
            int a = v[(i + m - 1) % m], b = v[i], c = v[(i + 1) % m];
            if (area(a, b, c) <= 0) continue;
            bool inside = false;
            for (int k : v) {
                if (k == a || k == b || k == c) continue;
                if (area(a, b, k) >= 0 && area(b, c, k) >= 0 && area(c, a, k) >= 0) {
                    inside = true;
                    break;
                }
            }
            if (!inside) ear = i;
        }
        if (ear == m) ear = 0;  // poligono degenerado: avanza igualmente
        out.insert(out.end(), {v[(ear + m - 1) % m], v[ear], v[(ear + 1) % m]});
        v.erase(v.begin() + ptrdiff_t(ear));
    }
    out.insert(out.end(), {v[0], v[1], v[2]});
}

// Identificador comun para los vertices que ocupan la misma posicion.
static std::vector<uint32_t> weld(const std::vector<Vertex>& v, uint32_t& count) {
    size_t cap = 16;
    while (cap < v.size() * 2) cap *= 2;
    std::vector<uint32_t> table(cap, UINT32_MAX), id(v.size()), first;
    first.reserve(v.size() / 4 + 1);
    for (size_t i = 0; i < v.size(); i++) {
        V3 p = v[i].p + V3{0, 0, 0};  // -0 -> +0
        uint32_t k[3];
        memcpy(k, &p, 12);
        uint64_t h = (k[0] * 0x9E3779B97F4A7C15ull) ^ (k[1] * 0xC2B2AE3D27D4EB4Full) ^ (k[2] * 0x165667B19E3779F9ull);
        h ^= h >> 32;
        for (size_t s = size_t(h) & (cap - 1);; s = (s + 1) & (cap - 1)) {
            if (table[s] == UINT32_MAX) {
                table[s] = id[i] = uint32_t(first.size());
                first.push_back(uint32_t(i));
                break;
            }
            const V3& o = v[first[table[s]]].p;
            if (o.x == p.x && o.y == p.y && o.z == p.z) {
                id[i] = table[s];
                break;
            }
        }
    }
    count = uint32_t(first.size());
    return id;
}

// Normales suavizadas salvo en aristas de mas de ~35 grados.
static void generateNormals(Mesh& m) {
    size_t nt = m.idx.size() / 3;
    std::vector<V3> face(nt);
    for (size_t t = 0; t < nt; t++) {
        V3 a = m.verts[m.idx[t * 3]].p;
        face[t] = cross(m.verts[m.idx[t * 3 + 1]].p - a, m.verts[m.idx[t * 3 + 2]].p - a);
    }
    if (nt > 2500000) {  // mallas enormes: media por vertice, sin duplicar memoria
        for (auto& v : m.verts) v.n = {};
        for (size_t i = 0; i < nt * 3; i++) {
            V3 f = face[i / 3];
            float l = length(f);
            if (l > 0) m.verts[m.idx[i]].n = m.verts[m.idx[i]].n + f * (1 / std::sqrt(l));
        }
        for (auto& v : m.verts) v.n = normalize(v.n);
        return;
    }
    uint32_t np = 0;
    auto id = weld(m.verts, np);
    std::vector<uint32_t> start(size_t(np) + 1), adj(nt * 3);
    for (size_t i = 0; i < nt * 3; i++) start[id[m.idx[i]] + 1]++;
    for (size_t i = 0; i < np; i++) start[i + 1] += start[i];
    auto fill = start;
    for (size_t i = 0; i < nt * 3; i++) adj[fill[id[m.idx[i]]]++] = uint32_t(i / 3);
    std::vector<V3> unit(nt);
    for (size_t t = 0; t < nt; t++) unit[t] = normalize(face[t]);

    std::vector<Vertex> out(nt * 3);
    for (size_t i = 0; i < nt * 3; i++) {
        size_t t = i / 3;
        uint32_t p = id[m.idx[i]];
        V3 n = face[t];
        if (start[p + 1] - start[p] <= 256) {
            n = {};
            for (uint32_t k = start[p]; k < start[p + 1]; k++)
                if (dot(unit[adj[k]], unit[t]) > 0.82f) n = n + face[adj[k]];
        }
        out[i] = m.verts[m.idx[i]];
        n = normalize(n);
        out[i].n = dot(n, n) > 0 ? n : unit[t];
    }
    m.verts = std::move(out);
    std::iota(m.idx.begin(), m.idx.end(), 0u);
}

static void finalize(Model& m) {
    std::vector<Mesh> keep;
    m.mn = {FLT_MAX, FLT_MAX, FLT_MAX};
    m.mx = {-FLT_MAX, -FLT_MAX, -FLT_MAX};
    for (auto& k : m.meshes) {
        auto ok = [&](uint32_t i) {
            if (i >= k.verts.size()) return false;
            V3 p = k.verts[i].p;
            return std::fabs(p.x) < 1e30f && std::fabs(p.y) < 1e30f && std::fabs(p.z) < 1e30f;  // descarta NaN e infinitos
        };
        size_t w = 0;
        for (size_t i = 0; i + 2 < k.idx.size(); i += 3) {
            uint32_t a = k.idx[i], b = k.idx[i + 1], c = k.idx[i + 2];
            if (ok(a) && ok(b) && ok(c)) k.idx[w] = a, k.idx[w + 1] = b, k.idx[w + 2] = c, w += 3;
        }
        k.idx.resize(w);
        if (!w) continue;
        m.vertices += k.verts.size();
        if (m.zUp)
            for (auto& v : k.verts) v.p = {v.p.x, v.p.z, -v.p.y}, v.n = {v.n.x, v.n.z, -v.n.y};
        if (!k.hasNormals) generateNormals(k);
        for (uint32_t i : k.idx) {
            V3 p = k.verts[i].p;
            m.mn = {std::min(m.mn.x, p.x), std::min(m.mn.y, p.y), std::min(m.mn.z, p.z)};
            m.mx = {std::max(m.mx.x, p.x), std::max(m.mx.y, p.y), std::max(m.mx.z, p.z)};
        }
        m.triangles += w / 3;
        if (k.material < 0 || k.material >= int(m.materials.size())) k.material = -1;
        if (k.name.empty()) k.name = "Malla " + std::to_string(keep.size() + 1);
        keep.push_back(std::move(k));
    }
    m.meshes = std::move(keep);
    if (m.meshes.empty()) throw LoadError("El archivo no contiene ninguna malla visible.");

    const float* first = nullptr;
    for (auto& k : m.meshes) {
        if (k.hasColor) m.hasColorInfo = true;
        if (k.material < 0) continue;
        auto& mt = m.materials[k.material];
        if (mt.image >= int(m.images.size())) mt.image = -1;
        if (mt.image >= 0) m.hasColorInfo = true;
        // Un unico material gris no aporta nada: en ese caso se prefieren los colores por malla.
        float lo = std::min({mt.color[0], mt.color[1], mt.color[2]}), hi = std::max({mt.color[0], mt.color[1], mt.color[2]});
        if (hi - lo > 0.06f) m.hasColorInfo = true;
        if (!first) first = mt.color;
        else if (std::fabs(first[0] - mt.color[0]) > 0.06f) m.hasColorInfo = true;
    }
}

size_t pieceColors(const Model& m, std::vector<std::vector<uint32_t>>& out) {
    size_t pieces = 0;
    out.assign(m.meshes.size(), {});
    for (size_t k = 0; k < m.meshes.size(); k++) {
        auto& mesh = m.meshes[k];
        uint32_t np = 0;
        auto id = weld(mesh.verts, np);
        std::vector<uint32_t> parent(np), color(np, 0);
        std::iota(parent.begin(), parent.end(), 0u);
        auto find = [&](uint32_t a) {
            while (parent[a] != a) a = parent[a] = parent[parent[a]];
            return a;
        };
        for (size_t i = 0; i < mesh.idx.size(); i += 3) {
            uint32_t a = find(id[mesh.idx[i]]);
            for (int j = 1; j < 3; j++) {
                uint32_t b = find(id[mesh.idx[i + j]]);
                if (a != b) parent[b] = a;
            }
        }
        out[k].resize(mesh.verts.size(), 0xFFFFFFFF);
        for (uint32_t i : mesh.idx) {
            uint32_t r = find(id[i]);
            if (!color[r]) color[r] = paletteColor(pieces++);
            out[k][i] = color[r];
        }
    }
    return pieces;
}

bool loadModel(const std::wstring& path, Model& out, std::wstring& error) {
    try {
        std::wstring e = extOf(path), dir = dirOf(path);
        Bytes b = readFile(path);
        if (b.empty()) throw LoadError("El archivo está vacío.");
        out = {};
        out.format = toUtf8(e.substr(e.empty() ? 0 : 1));
        for (auto& c : out.format) c = char(toupper(c));
        if (e == L".obj") loadObj(b, dir, out);
        else if (e == L".stl") loadStl(b, out);
        else if (e == L".ply") loadPly(b, out);
        else if (e == L".off") loadOff(b, out);
        else if (e == L".glb" || e == L".gltf") loadGltf(b, dir, out);
        else if (e == L".fbx") loadFbx(b, dir, out);
        else if (e == L".3mf") load3mf(b, out);
        else if (e == L".dae") loadDae(b, dir, out);
        else throw LoadError("Formato no compatible.");
        Bytes().swap(b);
        finalize(out);
        return true;
    } catch (const LoadError& x) {
        error = toWide(x.what());
    } catch (const std::bad_alloc&) {
        error = L"No hay memoria suficiente para abrir este modelo.";
    } catch (const std::exception&) {
        error = L"El archivo está dañado o no se reconoce.";
    }
    return false;
}

}  // namespace vz
