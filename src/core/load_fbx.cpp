// Lector de FBX 7.x, binario y ASCII: mallas, jerarquia con pivotes, materiales y texturas.
#include <algorithm>
#include <cstring>
#include <map>

#include "model.h"

namespace vz {
namespace {

struct Prop {
    int64_t i = 0;
    double d = 0;
    std::string s;
    std::vector<double> arr;
};
struct Node {
    std::string name;
    std::vector<Prop> props;
    std::vector<Node> kids;
    const Node* child(std::string_view n) const {
        for (auto& k : kids)
            if (k.name == n) return &k;
        return nullptr;
    }
    // Array numerico de un hijo, tanto en binario como en ASCII.
    const std::vector<double>& array(std::string_view n) const {
        static const std::vector<double> none;
        const Node* k = child(n);
        if (!k) return none;
        if (auto a = k->child("a")) k = a;
        return k->props.empty() ? none : k->props[0].arr;
    }
    std::string str(std::string_view n) const {
        const Node* k = child(n);
        return k && !k->props.empty() ? k->props[0].s : std::string();
    }
    const std::vector<Prop>* p70(std::string_view n) const {
        if (auto ps = child("Properties70"))
            for (auto& p : ps->kids)
                if (p.props.size() >= 5 && p.props[0].s == n) return &p.props;
        return nullptr;
    }
    V3 vec(std::string_view n, V3 d = {}) const {
        auto p = p70(n);
        return p && p->size() >= 7 ? V3{float((*p)[4].d), float((*p)[5].d), float((*p)[6].d)} : d;
    }
    double num(std::string_view n, double d) const {
        auto p = p70(n);
        return p ? (*p)[4].d : d;
    }
};

[[noreturn]] void bad() { throw LoadError("El FBX está dañado o incompleto."); }

struct Binary {
    const Bytes& b;
    bool wide;
    template <class T>
    T get(size_t& at) const {
        T v;
        if (at + sizeof(T) > b.size()) bad();
        memcpy(&v, b.data() + at, sizeof(T));
        at += sizeof(T);
        return v;
    }
    uint64_t word(size_t& at) const { return wide ? get<uint64_t>(at) : get<uint32_t>(at); }

    template <class T>
    static void convert(const uint8_t* p, size_t n, std::vector<double>& out) {
        out.resize(n);
        for (size_t i = 0; i < n; i++) {
            T v;
            memcpy(&v, p + i * sizeof(T), sizeof(T));
            out[i] = double(v);
        }
    }
    Prop prop(size_t& at) const {
        Prop p;
        char t = get<char>(at);
        switch (t) {
            case 'Y': p.i = get<int16_t>(at), p.d = double(p.i); break;
            case 'C': case 'B': p.i = get<uint8_t>(at), p.d = double(p.i); break;
            case 'I': p.i = get<int32_t>(at), p.d = double(p.i); break;
            case 'L': p.i = get<int64_t>(at), p.d = double(p.i); break;
            case 'F': p.d = get<float>(at), p.i = 0; break;
            case 'D': p.d = get<double>(at), p.i = 0; break;
            case 'S': case 'R': {
                uint32_t n = get<uint32_t>(at);
                if (n > b.size() - at) bad();
                p.s.assign(reinterpret_cast<const char*>(b.data() + at), n);
                at += n;
                break;
            }
            case 'f': case 'd': case 'i': case 'l': case 'b': case 'c': {
                uint32_t n = get<uint32_t>(at), enc = get<uint32_t>(at), len = get<uint32_t>(at);
                size_t es = t == 'd' || t == 'l' ? 8 : t == 'b' || t == 'c' ? 1 : 4, need = n * es;
                if (len > b.size() - at) bad();
                const uint8_t* src = b.data() + at;
                at += len;
                Bytes tmp;
                if (enc == 1) {
                    if (need && (!inflateZlib(src, len, tmp, need) || tmp.size() < need)) bad();
                    src = tmp.data();
                } else if (len < need) bad();
                if (t == 'f') convert<float>(src, n, p.arr);
                else if (t == 'd') convert<double>(src, n, p.arr);
                else if (t == 'i') convert<int32_t>(src, n, p.arr);
                else if (t == 'l') convert<int64_t>(src, n, p.arr);
                else convert<uint8_t>(src, n, p.arr);
                break;
            }
            default: bad();
        }
        return p;
    }
    // false = registro nulo (fin de lista)
    bool node(size_t& at, Node& n, int depth) const {
        uint64_t end = word(at), np = word(at);
        word(at);
        uint8_t nl = get<uint8_t>(at);
        if (!end) return false;
        if (end > b.size() || end < at || nl > b.size() - at || depth > 64) bad();
        n.name.assign(reinterpret_cast<const char*>(b.data() + at), nl);
        at += nl;
        // Animaciones y poses no se usan: se saltan enteras.
        bool skip = n.name == "AnimationCurve" || n.name == "AnimationCurveNode" || n.name == "Pose" || n.name == "Takes";
        if (!skip) {
            for (uint64_t i = 0; i < np; i++) n.props.push_back(prop(at));
            while (at < end) {
                Node k;
                if (!node(at, k, depth + 1)) break;
                n.kids.push_back(std::move(k));
            }
        }
        at = size_t(end);
        return true;
    }
};

struct Ascii {
    const char *p, *e;
    void ws(bool lines) {
        while (p < e) {
            if (*p == ';')
                while (p < e && *p != '\n') ++p;
            else if ((unsigned char)*p <= ' ' && (lines || *p != '\n')) ++p;
            else break;
        }
    }
    bool node(Node& n, int depth) {
        ws(true);
        if (p >= e || *p == '}') return false;
        if (depth > 64) bad();
        const char* s = p;
        while (p < e && *p != ':' && *p != '\n') ++p;
        if (p >= e || *p != ':') bad();
        n.name.assign(s, p++);
        if (n.name == "a") {  // contenido de un array
            Prop a;
            for (;;) {
                double d;
                ws(true);
                if (p < e && *p == ',') {
                    ++p;
                    continue;
                }
                auto r = std::from_chars(p, e, d);
                if (r.ptr == p) break;
                p = r.ptr;
                a.arr.push_back(d);
            }
            n.props.push_back(std::move(a));
            return true;
        }
        for (;;) {
            ws(false);
            if (p >= e || *p == '\n' || *p == '}') break;
            if (*p == ',') {
                ++p, ws(true);
                continue;
            }
            if (*p == '{') {
                ++p;
                for (;;) {
                    Node k;
                    if (!node(k, depth + 1)) break;
                    n.kids.push_back(std::move(k));
                }
                if (p < e) ++p;
                break;
            }
            Prop v;
            if (*p == '"') {
                s = ++p;
                while (p < e && *p != '"') ++p;
                v.s.assign(s, p);
                if (p < e) ++p;
            } else {
                s = p;
                while (p < e && *p != ',' && (unsigned char)*p > ' ' && *p != '{' && *p != '}') ++p;
                v.s.assign(s, p);
                std::from_chars(s, p, v.i);
                std::from_chars(s, p, v.d);
            }
            n.props.push_back(std::move(v));
        }
        return true;
    }
};

std::string cleanName(std::string s) {
    if (size_t z = s.find('\0'); z != s.npos) s.resize(z);           // binario: "Nombre\0\1Clase"
    else if (size_t c = s.find("::"); c != s.npos) s.erase(0, c + 2);  // ASCII: "Clase::Nombre"
    return s;
}

Mat4 euler(V3 r, int order = 0) {
    static const int o[6][3] = {{2, 1, 0}, {1, 2, 0}, {0, 2, 1}, {2, 0, 1}, {1, 0, 2}, {0, 1, 2}};
    if (order < 0 || order > 5) order = 0;
    double a[3] = {r.x, r.y, r.z};
    Mat4 m;
    for (int k : o[order]) m = m * Mat4::rotate(k, a[k]);
    return m;
}
Mat4 move(V3 t) { return Mat4::translate(t.x, t.y, t.z); }
V3 neg(V3 v) { return v * -1.0f; }

Mat4 localMatrix(const Node& n) {
    V3 rp = n.vec("RotationPivot"), sp = n.vec("ScalingPivot"), s = n.vec("Lcl Scaling", {1, 1, 1});
    bool active = n.num("RotationActive", 0) != 0;
    Mat4 pre = active ? euler(n.vec("PreRotation")) : Mat4{}, post = active ? euler(n.vec("PostRotation")) : Mat4{};
    int order = active ? int(n.num("RotationOrder", 0)) : 0;
    return move(n.vec("Lcl Translation")) * move(n.vec("RotationOffset")) * move(rp) * pre * euler(n.vec("Lcl Rotation"), order) *
           post.inverse() * move(neg(rp)) * move(n.vec("ScalingOffset")) * move(sp) * Mat4::scale(s.x, s.y, s.z) * move(neg(sp));
}

// Capa de datos por vertice de una geometria (normales, UV, colores).
struct Layer {
    const std::vector<double>*data = nullptr, *index = nullptr;
    size_t width = 0;
    int map = 0;  // 0 esquina, 1 vertice, 2 poligono, 3 todo igual
    Layer() = default;
    Layer(const Node& geo, const char* elem, const char* d, const char* ix, size_t w) : width(w) {
        const Node* n = geo.child(elem);
        if (!n) return;
        data = &n->array(d);
        std::string m = n->str("MappingInformationType");
        map = m == "ByPolygonVertex" ? 0 : m == "ByVertice" || m == "ByVertex" ? 1 : m == "ByPolygon" ? 2 : 3;
        if (n->str("ReferenceInformationType") != "Direct" && !n->array(ix).empty()) index = &n->array(ix);
        if (data->empty()) data = nullptr;
    }
    const double* at(size_t corner, size_t vertex, size_t poly) const {
        if (!data) return nullptr;
        size_t i = map == 0 ? corner : map == 1 ? vertex : map == 2 ? poly : 0;
        if (index) {
            if (i >= index->size() || (*index)[i] < 0) return nullptr;
            i = size_t((*index)[i]);
        }
        return (i + 1) * width <= data->size() ? &(*data)[i * width] : nullptr;
    }
};

struct Loader {
    const std::wstring& dir;
    Model& m;
    Node root;
    std::map<int64_t, const Node*> obj;
    std::map<int64_t, std::vector<std::pair<int64_t, std::string>>> kids;  // padre -> (hijo, propiedad)
    std::map<int64_t, int64_t> parentModel;
    std::map<int64_t, int> matIds;

    int texture(int64_t id) {
        const Node* t = obj[id];
        for (auto& [vid, prop] : kids[id]) {
            const Node* v = obj[vid];
            if (!v || v->name != "Video") continue;
            const Node* c = v->child("Content");
            if (c && !c->props.empty() && c->props[0].s.size() > 64) {
                auto& s = c->props[0].s;
                Bytes data = s.find('\0') == s.npos && s.size() % 4 == 0 && s[0] != 'B' ? base64(s) : Bytes(s.begin(), s.end());
                m.images.emplace_back().bytes = std::move(data);
                return int(m.images.size()) - 1;
            }
        }
        for (auto key : {"RelativeFilename", "FileName"})
            if (int i = addImageFile(m, dir, t->str(key)); i >= 0) return i;
        return -1;
    }
    int material(int64_t id) {
        auto [it, isNew] = matIds.try_emplace(id, -1);
        if (!isNew) return it->second;
        const Node* n = obj[id];
        Material mt;
        mt.name = n->props.size() > 1 ? cleanName(n->props[1].s) : "";
        V3 c = n->vec("DiffuseColor", n->vec("Diffuse", {0.8f, 0.8f, 0.8f}));
        // El color FBX es lineal en la practica (Blender, Maya con gestion de color).
        mt.color[0] = float(linearToSrgb(c.x)), mt.color[1] = float(linearToSrgb(c.y)), mt.color[2] = float(linearToSrgb(c.z));
        double op = n->num("Opacity", 1 - n->num("TransparencyFactor", 0));
        if (op > 0.01 && op < 0.99) mt.color[3] = float(op), mt.blend = true;
        for (auto& [tid, prop] : kids[id]) {
            const Node* t = obj[tid];
            if (!t || t->name != "Texture") continue;
            if (prop == "DiffuseColor" || prop.find("baseColor") != prop.npos || prop.find("base_color") != prop.npos) {
                mt.image = texture(tid);
                if (mt.image >= 0) mt.color[0] = mt.color[1] = mt.color[2] = 1;
            }
        }
        m.materials.push_back(mt);
        return matIds[id] = int(m.materials.size()) - 1;
    }
    Mat4 global(int64_t id) {
        Mat4 r;
        for (int d = 0; d < 256; d++) {
            const Node* n = obj[id];
            if (!n) break;
            r = localMatrix(*n) * r;
            auto it = parentModel.find(id);
            if (it == parentModel.end()) break;
            id = it->second;
        }
        return r;
    }
    void geometry(const Node& g, int64_t modelId) {
        const Node* mn = obj[modelId];
        auto& pos = g.array("Vertices");
        auto& ix = g.array("PolygonVertexIndex");
        if (pos.empty() || ix.empty()) return;
        V3 gs = mn->vec("GeometricScaling", {1, 1, 1});
        Mat4 t = global(modelId) * move(mn->vec("GeometricTranslation")) * euler(mn->vec("GeometricRotation")) * Mat4::scale(gs.x, gs.y, gs.z);
        std::vector<int> mats;
        for (auto& [id, prop] : kids[modelId])
            if (obj[id] && obj[id]->name == "Material") mats.push_back(material(id));

        Layer nrm(g, "LayerElementNormal", "Normals", "NormalsIndex", 3), uv(g, "LayerElementUV", "UV", "UVIndex", 2),
            col(g, "LayerElementColor", "Colors", "ColorIndex", 4);
        const Node* lm = g.child("LayerElementMaterial");
        const std::vector<double>* mi = lm ? &lm->array("Materials") : nullptr;
        bool perPoly = lm && lm->str("MappingInformationType") == "ByPolygon";

        std::string name = mn->props.size() > 1 ? cleanName(mn->props[1].s) : "";
        std::map<int, size_t> bySlot;
        size_t firstMesh = m.meshes.size(), nv = pos.size() / 3;
        std::vector<V3> pts;
        std::vector<int> tris;
        std::vector<Vertex> poly;
        size_t polyNo = 0, start = 0;
        for (size_t i = 0; i < ix.size(); i++) {
            if (ix[i] >= 0) continue;
            poly.clear(), pts.clear();
            int slot = 0;
            if (mi && !mi->empty()) slot = int((*mi)[perPoly && polyNo < mi->size() ? polyNo : 0]);
            auto [it, isNew] = bySlot.try_emplace(slot, m.meshes.size());
            if (isNew) {
                Mesh& k = m.meshes.emplace_back();
                k.name = name;
                k.hasNormals = nrm.data != nullptr;
                k.hasColor = col.data != nullptr;
                k.material = slot >= 0 && size_t(slot) < mats.size() ? mats[slot] : -1;
            }
            Mesh& me = m.meshes[it->second];
            for (size_t c = start; c <= i; c++) {
                int64_t vi = int64_t(ix[c]);
                if (vi < 0) vi = -vi - 1;
                Vertex v;
                if (size_t(vi) < nv) v.p = t.point({float(pos[vi * 3]), float(pos[vi * 3 + 1]), float(pos[vi * 3 + 2])});
                if (auto n = nrm.at(c, size_t(vi), polyNo)) v.n = t.normal({float(n[0]), float(n[1]), float(n[2])});
                if (auto q = uv.at(c, size_t(vi), polyNo)) v.u = float(q[0]), v.v = float(1 - q[1]);
                if (auto q = col.at(c, size_t(vi), polyNo)) v.color = packColor(q[0], q[1], q[2], 1);
                poly.push_back(v);
                pts.push_back(v.p);
            }
            triangulate(pts.data(), int(pts.size()), tris);
            uint32_t base = uint32_t(me.verts.size());
            me.verts.insert(me.verts.end(), poly.begin(), poly.end());
            for (int k : tris) me.idx.push_back(base + uint32_t(k));
            start = i + 1;
            polyNo++;
        }
        if (bySlot.size() > 1)
            for (size_t i = firstMesh; i < m.meshes.size(); i++)
                if (int k = m.meshes[i].material; k >= 0) m.meshes[i].name += " · " + m.materials[k].name;
    }
    void run(const Bytes& b) {
        if (b.size() > 27 && !memcmp(b.data(), "Kaydara FBX Binary", 18)) {
            uint32_t ver;
            memcpy(&ver, b.data() + 23, 4);
            if (ver < 7000) throw LoadError("Es un FBX 6.x o anterior; vuelve a exportarlo como FBX 7 (2011 o posterior).");
            Binary r{b, ver >= 7500};
            for (size_t at = 27; at < b.size();) {
                Node n;
                if (!r.node(at, n, 0)) break;
                root.kids.push_back(std::move(n));
            }
        } else {
            if (memchr(b.data(), 0, std::min<size_t>(b.size(), 256))) bad();
            Ascii r{reinterpret_cast<const char*>(b.data()), reinterpret_cast<const char*>(b.data() + b.size())};
            for (;;) {
                Node n;
                if (!r.node(n, 0)) break;
                root.kids.push_back(std::move(n));
            }
        }
        if (auto gs = root.child("GlobalSettings")) m.zUp = int(gs->num("UpAxis", 1)) == 2;
        const Node* objects = root.child("Objects");
        if (!objects) bad();
        for (auto& n : objects->kids)
            if (!n.props.empty() && n.props[0].i) obj[n.props[0].i] = &n;
        if (obj.empty()) throw LoadError("Es un FBX 6.x o anterior; vuelve a exportarlo como FBX 7 (2011 o posterior).");
        if (auto cs = root.child("Connections"))
            for (auto& c : cs->kids) {
                if (c.props.size() < 3) continue;
                int64_t child = c.props[1].i, parent = c.props[2].i;
                kids[parent].emplace_back(child, c.props.size() > 3 ? c.props[3].s : "");
                auto a = obj.find(child), p = obj.find(parent);
                if (a != obj.end() && p != obj.end() && a->second->name == "Model" && p->second->name == "Model") parentModel[child] = parent;
            }
        for (auto& n : objects->kids) {
            if (n.name != "Model" || n.props.empty()) continue;
            int64_t id = n.props[0].i;
            auto list = kids[id];
            for (auto& [k, prop] : list)
                if (auto it = obj.find(k); it != obj.end() && it->second && it->second->name == "Geometry") geometry(*it->second, id);
        }
    }
};

}  // namespace

void loadFbx(const Bytes& b, const std::wstring& dir, Model& m) {
    Loader l{dir, m};
    l.run(b);
}

}  // namespace vz
