// Lectores de OBJ/MTL, STL, PLY y OFF.
#include <algorithm>
#include <cstring>
#include <map>
#include <unordered_map>

#include "model.h"

namespace vz {
namespace {

std::string_view text(const Bytes& b) { return {reinterpret_cast<const char*>(b.data()), b.size()}; }

// Itera lineas; une las que acaban en '\' (permitido en OBJ).
struct Lines {
    std::string_view s;
    std::string joined;
    bool next(std::string_view& line) {
        if (s.empty()) return false;
        line = cut();
        if (!line.empty() && line.back() == '\\') {
            joined.assign(line.substr(0, line.size() - 1));
            while (!s.empty()) {
                auto l = cut();
                bool more = !l.empty() && l.back() == '\\';
                joined += ' ';
                joined += more ? l.substr(0, l.size() - 1) : l;
                if (!more) break;
            }
            line = joined;
        }
        return true;
    }
    std::string_view cut() {
        size_t n = s.find('\n');
        auto l = s.substr(0, n);
        s.remove_prefix(n == std::string_view::npos ? s.size() : n + 1);
        while (!l.empty() && (unsigned char)l.back() <= ' ') l.remove_suffix(1);
        return l;
    }
};

std::string rest(Scanner& sc) {
    sc.skip();
    return {sc.p, size_t(sc.e - sc.p)};
}

void loadMtl(const std::wstring& path, const std::wstring& dir, Model& m, std::map<std::string, int>& ids) {
    Bytes b = readFile(path);
    Lines ls{text(b), {}};
    std::string_view l;
    Material* cur = nullptr;
    while (ls.next(l)) {
        Scanner sc(l);
        auto w = sc.word();
        if (w == "newmtl") {
            std::string n = rest(sc);
            auto [it, isNew] = ids.try_emplace(n, int(m.materials.size()));
            if (isNew) m.materials.emplace_back().name = n;
            cur = &m.materials[it->second];
        } else if (!cur) {
            continue;
        } else if (w == "Kd") {
            sc.num(cur->color[0]) && sc.num(cur->color[1]) && sc.num(cur->color[2]);
        } else if (w == "d" || w == "Tr") {
            float d;
            if (sc.num(d)) {
                cur->color[3] = w == "d" ? d : 1 - d;
                cur->blend = cur->color[3] < 0.99f && cur->color[3] > 0;
                if (cur->color[3] <= 0) cur->color[3] = 1;  // exportadores que escriben 0 = opaco
            }
        } else if (w == "map_Kd") {
            std::string f = rest(sc);
            int img = addImageFile(m, dir, f);
            if (img < 0 && !f.empty() && f[0] == '-') {  // lleva opciones: el nombre es la ultima palabra
                size_t i = f.find_last_of(' ');
                if (i != std::string::npos) img = addImageFile(m, dir, f.substr(i + 1));
            }
            cur->image = img;
            if (img >= 0) cur->color[0] = cur->color[1] = cur->color[2] = 1;
        }
    }
}

struct KeyHash {
    size_t operator()(const std::array<int, 3>& k) const {
        uint64_t h = uint64_t(uint32_t(k[0])) * 0x9E3779B97F4A7C15ull ^ uint64_t(uint32_t(k[1])) * 0xC2B2AE3D27D4EB4Full ^
                     uint64_t(uint32_t(k[2])) * 0x165667B19E3779F9ull;
        return size_t(h ^ h >> 29);
    }
};

}  // namespace

void loadObj(const Bytes& b, const std::wstring& dir, Model& m) {
    // .obj tambien es la extension de los archivos objeto de los compiladores.
    if (std::memchr(b.data(), 0, std::min<size_t>(b.size(), 512)))
        throw LoadError("No es un modelo OBJ de texto (parece un archivo objeto de compilador).");
    std::vector<V3> pos, nrm;
    std::vector<uint32_t> col;
    std::vector<std::array<float, 2>> uv;
    std::map<std::string, int> mats;
    std::map<std::pair<std::string, int>, int> meshIds;
    struct Build {
        std::unordered_map<std::array<int, 3>, uint32_t, KeyHash> map;
        bool allNormals = true;
    };
    std::vector<Build> builds;
    std::string group;
    int mat = -1, cur = -1;
    std::vector<std::array<int, 3>> poly;
    std::vector<V3> pts;
    std::vector<int> tris;

    Lines ls{text(b), {}};
    std::string_view l;
    while (ls.next(l)) {
        Scanner sc(l);
        auto w = sc.word();
        if (w == "v") {
            V3 p;
            float c[3];
            if (!(sc.num(p.x) && sc.num(p.y) && sc.num(p.z))) p = {};
            if (sc.num(c[0]) && sc.num(c[1]) && sc.num(c[2])) {
                col.resize(pos.size(), 0xFFFFFFFF);
                col.push_back(packColor(c[0], c[1], c[2]));
            }
            pos.push_back(p);
        } else if (w == "vt") {
            std::array<float, 2> t{};
            sc.num(t[0]) && sc.num(t[1]);
            uv.push_back(t);
        } else if (w == "vn") {
            V3 n;
            sc.num(n.x) && sc.num(n.y) && sc.num(n.z);
            nrm.push_back(n);
        } else if (w == "f") {
            poly.clear();
            while (!sc.done()) {
                std::array<int, 3> k{-1, -1, -1};
                size_t counts[3] = {pos.size(), uv.size(), nrm.size()};
                bool any = false;
                for (int i = 0; i < 3; i++) {
                    int64_t v;
                    if (sc.p < sc.e && *sc.p != '/' && (unsigned char)*sc.p > ' ' && sc.integer(v)) {
                        any = true;
                        v = v < 0 ? int64_t(counts[i]) + v : v - 1;
                        if (v >= 0 && v < int64_t(counts[i])) k[i] = int(v);
                    }
                    if (sc.p < sc.e && *sc.p == '/') ++sc.p;
                    else break;
                }
                if (!any) sc.word();
                if (k[0] >= 0) poly.push_back(k);
            }
            if (poly.size() < 3) continue;
            if (cur < 0) {
                auto [it, isNew] = meshIds.try_emplace({group, mat}, int(m.meshes.size()));
                if (isNew) {
                    m.meshes.emplace_back().material = mat;
                    m.meshes.back().name = group;
                    builds.emplace_back();
                }
                cur = it->second;
            }
            Mesh& me = m.meshes[cur];
            Build& bd = builds[cur];
            pts.clear();
            for (auto& k : poly) pts.push_back(pos[k[0]]);
            triangulate(pts.data(), int(pts.size()), tris);
            for (int t : tris) {
                auto& k = poly[t];
                auto [it, isNew] = bd.map.try_emplace(k, uint32_t(me.verts.size()));
                if (isNew) {
                    Vertex v;
                    v.p = pos[k[0]];
                    if (k[1] >= 0) v.u = uv[k[1]][0], v.v = 1 - uv[k[1]][1];
                    if (k[2] >= 0) v.n = nrm[k[2]];
                    else bd.allNormals = false;
                    if (size_t(k[0]) < col.size()) v.color = col[k[0]], me.hasColor = true;
                    me.verts.push_back(v);
                }
                me.idx.push_back(it->second);
            }
        } else if (w == "o" || w == "g") {
            group = rest(sc);
            cur = -1;
        } else if (w == "usemtl") {
            auto it = mats.find(rest(sc));
            mat = it == mats.end() ? -1 : it->second;
            cur = -1;
        } else if (w == "mtllib") {
            std::wstring p = findSibling(dir, rest(sc));
            if (!p.empty()) try {
                    loadMtl(p, dir, m, mats);
                } catch (const LoadError&) {
                }
        }
    }
    // Si un grupo se reparte entre varios materiales, distingue los nombres.
    std::map<std::string, int> uses;
    for (auto& k : m.meshes) uses[k.name]++;
    for (size_t i = 0; i < m.meshes.size(); i++) {
        auto& k = m.meshes[i];
        k.hasNormals = builds[i].allNormals;
        if (k.material >= 0 && (k.name.empty() || uses[k.name] > 1))
            k.name += (k.name.empty() ? "" : " · ") + m.materials[k.material].name;
    }
}

// ---------------------------------------------------------------- STL

void loadStl(const Bytes& b, Model& m) {
    m.zUp = true;
    uint32_t n = 0;
    if (b.size() >= 84) memcpy(&n, b.data() + 80, 4);
    bool solid = b.size() > 5 && !memcmp(b.data(), "solid", 5);
    bool fits = b.size() >= 84 && n && (b.size() - 84) / 50 >= n;
    if (fits && (!solid || b.size() == 84 + size_t(n) * 50 || memchr(b.data(), 0, 84))) {
        Mesh& me = m.meshes.emplace_back();
        me.verts.resize(size_t(n) * 3);
        me.idx.resize(size_t(n) * 3);
        for (size_t i = 0; i < n; i++) {
            const uint8_t* f = b.data() + 84 + i * 50 + 12;
            for (int j = 0; j < 3; j++) {
                memcpy(&me.verts[i * 3 + j].p, f + j * 12, 12);
                me.idx[i * 3 + j] = uint32_t(i * 3 + j);
            }
        }
        return;
    }
    if (!solid && !memchr(b.data(), 'v', b.size())) throw LoadError("El STL está dañado o incompleto.");
    Lines ls{text(b), {}};
    std::string_view l;
    while (ls.next(l)) {
        Scanner sc(l);
        auto w = sc.word();
        if (w == "solid") {
            m.meshes.emplace_back().name = rest(sc);
        } else if (w == "vertex") {
            if (m.meshes.empty()) m.meshes.emplace_back();
            Vertex v;
            if (!(sc.num(v.p.x) && sc.num(v.p.y) && sc.num(v.p.z))) v.p.x = NAN;
            Mesh& me = m.meshes.back();
            me.idx.push_back(uint32_t(me.verts.size()));
            me.verts.push_back(v);
        }
    }
}

// ---------------------------------------------------------------- PLY

// Una nube de puntos se dibuja como pequenos tetraedros.
static void pointCloud(Mesh& me) {
    size_t n = me.verts.size(), step = n / 700000 + 1;
    V3 lo{FLT_MAX, FLT_MAX, FLT_MAX}, hi{-FLT_MAX, -FLT_MAX, -FLT_MAX};
    for (auto& v : me.verts) {
        lo = {std::min(lo.x, v.p.x), std::min(lo.y, v.p.y), std::min(lo.z, v.p.z)};
        hi = {std::max(hi.x, v.p.x), std::max(hi.y, v.p.y), std::max(hi.z, v.p.z)};
    }
    float r = length(hi - lo) * std::clamp(0.35f / std::sqrt(float(n / step + 1)), 0.0008f, 0.02f);
    static const V3 d[4] = {{1, 1, 1}, {1, -1, -1}, {-1, 1, -1}, {-1, -1, 1}};
    static const int f[12] = {0, 1, 2, 0, 3, 1, 0, 2, 3, 1, 3, 2};
    std::vector<Vertex> out;
    for (size_t i = 0; i < n; i += step) {
        uint32_t base = uint32_t(out.size());
        for (auto& k : d) {
            Vertex v = me.verts[i];
            v.p = v.p + k * r;
            if (!me.hasNormals) v.n = normalize(k);
            out.push_back(v);
        }
        for (int k : f) me.idx.push_back(base + uint32_t(k));
    }
    me.verts = std::move(out);
    me.hasNormals = true;
}

void loadPly(const Bytes& b, Model& m) {
    struct Prop {
        std::string name;
        int type = 0, count = -1;  // count: tipo del contador si es lista
    };
    struct Elem {
        std::string name;
        uint64_t n = 0;
        std::vector<Prop> props;
    };
    static const std::map<std::string, int, std::less<>> types = {
        {"char", 0},  {"int8", 0},  {"uchar", 1},  {"uint8", 1},   {"short", 2}, {"int16", 2},   {"ushort", 3}, {"uint16", 3},
        {"int", 4},   {"int32", 4}, {"uint", 5},   {"uint32", 5},  {"float", 6}, {"float32", 6}, {"double", 7}, {"float64", 7}};
    static const int sizes[] = {1, 1, 2, 2, 4, 4, 4, 8};
    auto type = [&](std::string_view s) {
        auto it = types.find(s);
        if (it == types.end()) throw LoadError("Cabecera PLY no reconocida.");
        return it->second;
    };
    if (b.size() < 4 || memcmp(b.data(), "ply", 3)) throw LoadError("No es un archivo PLY válido.");
    std::vector<Elem> elems;
    bool ascii = false, big = false, ended = false;
    Lines ls{text(b), {}};
    std::string_view l;
    while (ls.next(l)) {
        Scanner sc(l);
        auto w = sc.word();
        if (w == "format") {
            auto f = sc.word();
            ascii = f == "ascii";
            big = f == "binary_big_endian";
        } else if (w == "element") {
            Elem e;
            e.name = sc.word();
            int64_t n = 0;
            sc.integer(n);
            e.n = uint64_t(std::max<int64_t>(n, 0));
            elems.push_back(e);
        } else if (w == "property" && !elems.empty()) {
            Prop p;
            auto t = sc.word();
            if (t == "list") p.count = type(sc.word()), t = sc.word();
            p.type = type(t);
            p.name = sc.word();
            elems.back().props.push_back(p);
        } else if (w == "end_header") {
            ended = true;
            break;
        }
    }
    if (!ended) throw LoadError("Cabecera PLY incompleta.");
    Scanner sc(ls.s);
    const uint8_t *p = reinterpret_cast<const uint8_t*>(ls.s.data()), *end = b.data() + b.size();
    auto read = [&](int t) -> double {
        if (ascii) {
            double d;
            if (!sc.num(d)) {
                if (sc.done()) throw LoadError("El PLY está incompleto.");
                sc.word();
                return NAN;
            }
            return d;
        }
        int s = sizes[t];
        if (end - p < s) throw LoadError("El PLY está incompleto.");
        uint8_t v[8];
        for (int i = 0; i < s; i++) v[i] = p[big ? s - 1 - i : i];
        p += s;
        auto as = [&](auto x) {
            memcpy(&x, v, sizeof x);
            return double(x);
        };
        switch (t) {
            case 0: return as(int8_t{});
            case 1: return as(uint8_t{});
            case 2: return as(int16_t{});
            case 3: return as(uint16_t{});
            case 4: return as(int32_t{});
            case 5: return as(uint32_t{});
            case 6: return as(float{});
            default: return as(double{});
        }
    };
    Mesh& me = m.meshes.emplace_back();
    std::vector<double> list;
    std::vector<V3> pts;
    std::vector<int> tris;
    for (auto& e : elems) {
        bool isV = e.name == "vertex", isF = e.name == "face" || e.name == "tristrips";
        std::vector<int> role;
        for (auto& pr : e.props) {
            static const char* names[] = {"x",   "y",    "z",     "nx",   "ny",    "nz", "red", "green", "blue",
                                          "alpha", "s",  "t",     "u",    "v",     "texture_u", "texture_v", "r", "g", "b", "a"};
            static const int roles[] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 10, 11, 10, 11, 6, 7, 8, 9};
            int r = -1;
            for (int i = 0; i < 20; i++)
                if (pr.name == names[i]) r = roles[i];
            if (isV && r >= 3 && r <= 5) me.hasNormals = true;
            if (isV && r >= 6 && r <= 8) me.hasColor = true;
            role.push_back(r);
        }
        if (isV) me.verts.reserve(size_t(std::min<uint64_t>(e.n, b.size() / 3)));
        for (uint64_t i = 0; i < e.n; i++) {
            double val[12] = {0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 0, 0};
            for (size_t k = 0; k < e.props.size(); k++) {
                auto& pr = e.props[k];
                if (pr.count >= 0) {
                    double c = read(pr.count);
                    if (!(c >= 0 && c <= double(b.size()))) throw LoadError("El PLY está dañado.");
                    list.clear();
                    for (size_t j = 0; j < size_t(c); j++) list.push_back(read(pr.type));
                    if (!isF || (pr.name != "vertex_indices" && pr.name != "vertex_index")) continue;
                    if (e.name == "tristrips") {
                        for (size_t j = 0, run = 0; j < list.size(); j++) {
                            if (list[j] < 0) run = 0;
                            else if (++run >= 3)
                                for (int q = 2; q >= 0; q--) me.idx.push_back(uint32_t(list[j - q]));
                        }
                        continue;
                    }
                    pts.clear();
                    for (double d : list)
                        if (d >= 0 && d < double(me.verts.size())) pts.push_back(me.verts[size_t(d)].p);
                    if (pts.size() != list.size()) continue;
                    triangulate(pts.data(), int(pts.size()), tris);
                    for (int t : tris) me.idx.push_back(uint32_t(list[t]));
                } else {
                    double d = read(pr.type);
                    if (role[k] >= 0) {
                        if (role[k] >= 6 && role[k] <= 9 && pr.type < 6) d /= pr.type < 2 ? 255.0 : pr.type < 4 ? 65535.0 : 255.0;
                        val[role[k]] = d;
                    }
                }
            }
            if (!isV) continue;
            Vertex v;
            v.p = {float(val[0]), float(val[1]), float(val[2])};
            v.n = {float(val[3]), float(val[4]), float(val[5])};
            v.color = packColor(val[6], val[7], val[8], 1);
            v.u = float(val[10]), v.v = float(1 - val[11]);
            me.verts.push_back(v);
        }
    }
    if (me.idx.empty() && !me.verts.empty()) {
        me.name = "Nube de puntos";
        pointCloud(me);
    }
}

// ---------------------------------------------------------------- OFF

void loadOff(const Bytes& b, Model& m) {
    // Quita comentarios y trabaja por lineas: tras los indices puede haber colores.
    Lines ls{text(b), {}};
    std::string_view l;
    auto next = [&]() {
        while (ls.next(l)) {
            l = l.substr(0, l.find('#'));
            Scanner sc(l);
            if (!sc.done()) return true;
        }
        throw LoadError("El OFF está incompleto.");
    };
    next();
    Scanner sc(l);
    auto head = sc.word();
    if (head.size() < 3 || head.substr(head.size() - 3) != "OFF") throw LoadError("No es un archivo OFF válido.");
    bool hasN = head.find('N') != head.npos, hasC = head.find('C') != head.npos, has4 = head.find('4') != head.npos;
    if (sc.done()) next(), sc = Scanner(l);
    int64_t nv = 0, nf = 0;
    if (!sc.integer(nv) || !sc.integer(nf) || nv < 0 || nf < 0) throw LoadError("El OFF está dañado.");
    Mesh& me = m.meshes.emplace_back();
    auto color = [](Scanner& s, uint32_t& c) {
        double k[3];
        if (!(s.num(k[0]) && s.num(k[1]) && s.num(k[2]))) return false;
        double q = k[0] > 1 || k[1] > 1 || k[2] > 1 ? 255 : 1;
        c = packColor(k[0] / q, k[1] / q, k[2] / q);
        return true;
    };
    for (int64_t i = 0; i < nv; i++) {
        next();
        Scanner s(l);
        Vertex v;
        float w;
        if (!(s.num(v.p.x) && s.num(v.p.y) && s.num(v.p.z))) throw LoadError("El OFF está dañado.");
        if (has4) s.num(w);
        if (hasN) me.hasNormals = s.num(v.n.x) && s.num(v.n.y) && s.num(v.n.z);
        if (hasC && color(s, v.color)) me.hasColor = true;
        me.verts.push_back(v);
    }
    std::vector<V3> pts;
    std::vector<int64_t> face;
    std::vector<int> tris;
    for (int64_t i = 0; i < nf; i++) {
        next();
        Scanner s(l);
        int64_t n = 0, k;
        s.integer(n);
        face.clear(), pts.clear();
        while (n-- > 0 && s.integer(k))
            if (k >= 0 && k < nv) face.push_back(k), pts.push_back(me.verts[size_t(k)].p);
        triangulate(pts.data(), int(pts.size()), tris);
        uint32_t c = 0;
        if (!hasC && color(s, c)) {  // color por cara: vertices propios
            me.hasColor = true;
            uint32_t base = uint32_t(me.verts.size());
            for (int64_t f : face) me.verts.push_back(me.verts[size_t(f)]), me.verts.back().color = c;
            for (int t : tris) me.idx.push_back(base + uint32_t(t));
        } else
            for (int t : tris) me.idx.push_back(uint32_t(face[t]));
    }
}

}  // namespace vz
