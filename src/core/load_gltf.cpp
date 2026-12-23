// Lector de glTF 2.0 (.gltf y .glb), con jerarquia, skinning en pose de reposo y texturas.
#include <algorithm>
#include <cstring>

#include "model.h"

namespace vz {
namespace {

struct Json {
    enum T { Null, Bool, Num, Str, Arr, Obj } t = Null;
    double n = 0;
    std::string s;
    std::vector<Json> a;
    std::vector<std::string> k;  // claves de 'a' cuando es objeto

    const Json& operator[](std::string_view key) const {
        for (size_t i = 0; i < k.size(); i++)
            if (k[i] == key) return a[i];
        static const Json none;
        return none;
    }
    const Json& operator[](size_t i) const {
        static const Json none;
        return t == Arr && i < a.size() ? a[i] : none;
    }
    explicit operator bool() const { return t != Null; }
    double num(double d = 0) const { return t == Num || t == Bool ? n : d; }
    int idx(int d = -1) const { return t == Num && n >= 0 && n < 2e9 ? int(n) : d; }
};

struct Parser {
    const char *p, *e;
    void ws() {
        while (p < e && (unsigned char)*p <= ' ') ++p;
    }
    [[noreturn]] void bad() { throw LoadError("El JSON del glTF está dañado."); }
    std::string str() {
        std::string r;
        for (++p; p < e && *p != '"'; ++p) {
            if (*p != '\\') {
                r += *p;
                continue;
            }
            if (++p >= e) bad();
            switch (*p) {
                case 'n': r += '\n'; break;
                case 't': r += '\t'; break;
                case 'u': {
                    unsigned c = 0;
                    if (e - p < 5) bad();
                    std::from_chars(p + 1, p + 5, c, 16);
                    p += 4;
                    if (c < 0x80) r += char(c);
                    else if (c < 0x800) r += char(0xC0 | c >> 6), r += char(0x80 | (c & 63));
                    else r += char(0xE0 | c >> 12), r += char(0x80 | (c >> 6 & 63)), r += char(0x80 | (c & 63));
                    break;
                }
                default: r += *p;
            }
        }
        if (p >= e) bad();
        ++p;
        return r;
    }
    Json val(int depth = 0) {
        ws();
        if (p >= e || depth > 200) bad();
        Json j;
        if (*p == '{' || *p == '[') {
            bool o = *p == '{';
            char close = o ? '}' : ']';
            j.t = o ? Json::Obj : Json::Arr;
            ++p, ws();
            while (p < e && *p != close) {
                if (o) {
                    if (*p != '"') bad();
                    j.k.push_back(str());
                    ws();
                    if (p >= e || *p++ != ':') bad();
                }
                j.a.push_back(val(depth + 1));
                ws();
                if (p < e && *p == ',') ++p, ws();
                else if (p >= e || *p != close) bad();
            }
            if (p >= e) bad();
            ++p;
        } else if (*p == '"') {
            j.t = Json::Str;
            j.s = str();
        } else if (*p == 't' || *p == 'f' || *p == 'n') {
            j.t = *p == 'n' ? Json::Null : Json::Bool;
            j.n = *p == 't';
            while (p < e && *p >= 'a' && *p <= 'z') ++p;
        } else {
            j.t = Json::Num;
            auto r = std::from_chars(p, e, j.n);
            if (r.ptr == p) bad();
            p = r.ptr;
        }
        return j;
    }
};

std::string percentDecode(const std::string& s) {
    std::string r;
    for (size_t i = 0; i < s.size(); i++) {
        unsigned c;
        if (s[i] == '%' && i + 2 < s.size() && std::from_chars(&s[i + 1], &s[i + 1] + 2, c, 16).ptr == &s[i + 1] + 2)
            r += char(c), i += 2;
        else r += s[i];
    }
    return r;
}

struct Loader {
    Model& m;
    const std::wstring& dir;
    Json g;
    std::vector<Bytes> buffers;
    std::vector<Mat4> world;
    std::vector<int> imageMap;

    Bytes uri(const std::string& u) {
        if (u.rfind("data:", 0) == 0) {
            size_t c = u.find(',');
            return c == u.npos ? Bytes{} : base64(std::string_view(u).substr(c + 1));
        }
        std::wstring p = findSibling(dir, percentDecode(u));
        if (p.empty()) throw LoadError("Falta el archivo «" + u + "» que acompaña a este glTF.");
        return readFile(p);
    }
    std::pair<const uint8_t*, size_t> view(int i, size_t& stride) {
        const Json& v = g["bufferViews"][size_t(i)];
        int b = v["buffer"].idx();
        size_t off = size_t(v["byteOffset"].num()), len = size_t(v["byteLength"].num());
        if (i < 0 || b < 0 || b >= int(buffers.size()) || off > buffers[b].size() || len > buffers[b].size() - off)
            throw LoadError("El glTF está incompleto: faltan datos binarios.");
        stride = size_t(v["byteStride"].num());
        return {buffers[b].data() + off, len};
    }
    static double comp(const uint8_t* p, int type, bool norm) {
        auto as = [&](auto x) {
            memcpy(&x, p, sizeof x);
            return x;
        };
        switch (type) {
            case 5120: return norm ? std::max(as(int8_t{}) / 127.0, -1.0) : as(int8_t{});
            case 5121: return norm ? as(uint8_t{}) / 255.0 : as(uint8_t{});
            case 5122: return norm ? std::max(as(int16_t{}) / 32767.0, -1.0) : as(int16_t{});
            case 5123: return norm ? as(uint16_t{}) / 65535.0 : as(uint16_t{});
            case 5125: return as(uint32_t{});
            default: return as(float{});
        }
    }
    static size_t compSize(int t) { return t == 5120 || t == 5121 ? 1 : t == 5122 || t == 5123 ? 2 : 4; }

    // Devuelve 'count * n' numeros.
    std::vector<double> accessor(int i, int& n) {
        const Json& a = g["accessors"][size_t(i)];
        if (i < 0 || !a) return {};
        const std::string& ty = a["type"].s;
        n = ty == "SCALAR" ? 1 : ty == "VEC2" ? 2 : ty == "VEC3" ? 3 : ty == "VEC4" ? 4 : ty == "MAT4" ? 16 : 0;
        int ct = a["componentType"].idx();
        size_t count = size_t(a["count"].num()), cs = compSize(ct), off = size_t(a["byteOffset"].num());
        bool norm = a["normalized"].num() != 0;
        if (!n || count > (1u << 30)) throw LoadError("El glTF está dañado.");
        std::vector<double> r;
        if (a["bufferView"]) {
            size_t stride;
            auto [p, len] = view(a["bufferView"].idx(), stride);
            if (!stride) stride = cs * size_t(n);
            if (count && (off > len || (count - 1) * stride + cs * size_t(n) > len - off))
                throw LoadError("El glTF está incompleto: faltan datos binarios.");
            r.resize(count * size_t(n));
            for (size_t k = 0; k < count; k++)
                for (int c = 0; c < n; c++) r[k * n + c] = comp(p + off + k * stride + size_t(c) * cs, ct, norm);
        } else {
            if (count > 50000000) throw LoadError("El glTF está dañado.");
            r.resize(count * size_t(n));
        }
        if (const Json& sp = a["sparse"]) {
            size_t sc = size_t(sp["count"].num()), st;
            int it = sp["indices"]["componentType"].idx();
            auto [ip, il] = view(sp["indices"]["bufferView"].idx(), st);
            auto [vp, vl] = view(sp["values"]["bufferView"].idx(), st);
            size_t io = size_t(sp["indices"]["byteOffset"].num()), vo = size_t(sp["values"]["byteOffset"].num());
            for (size_t k = 0; k < sc; k++) {
                size_t ia = io + k * compSize(it), va = vo + k * cs * size_t(n);
                if (ia + compSize(it) > il || va + cs * size_t(n) > vl) break;
                size_t dst = size_t(comp(ip + ia, it, false));
                if (dst < count)
                    for (int c = 0; c < n; c++) r[dst * n + c] = comp(vp + va + size_t(c) * cs, ct, norm);
            }
        }
        return r;
    }

    int image(int tex) {
        const Json& t = g["textures"][size_t(tex)];
        if (tex < 0 || !t) return -1;
        int src = t["source"].idx();
        if (src < 0) src = t["extensions"]["EXT_texture_webp"]["source"].idx();
        const Json& im = g["images"][size_t(src)];
        if (src < 0 || !im) return -1;
        if (imageMap.size() <= size_t(src)) imageMap.resize(size_t(src) + 1, -2);
        int& slot = imageMap[src];
        if (slot != -2) return slot;
        slot = -1;
        if (im["bufferView"]) {
            size_t st;
            auto [p, len] = view(im["bufferView"].idx(), st);
            m.images.emplace_back().bytes.assign(p, p + len);
            slot = int(m.images.size()) - 1;
        } else if (im["uri"].s.rfind("data:", 0) == 0) {
            m.images.emplace_back().bytes = uri(im["uri"].s);
            slot = int(m.images.size()) - 1;
        } else slot = addImageFile(m, dir, percentDecode(im["uri"].s));
        return slot;
    }

    void materials(std::vector<int>& uvSet) {
        for (auto& j : g["materials"].a) {
            Material mt;
            mt.name = j["name"].s;
            const Json* pbr = &j["pbrMetallicRoughness"];
            const Json *f = &(*pbr)["baseColorFactor"], *t = &(*pbr)["baseColorTexture"];
            if (auto& sg = j["extensions"]["KHR_materials_pbrSpecularGlossiness"]) f = &sg["diffuseFactor"], t = &sg["diffuseTexture"];
            for (size_t i = 0; i < 4; i++) {
                double c = (*f)[i].num(1);
                mt.color[i] = float(i < 3 ? linearToSrgb(c) : c);
            }
            mt.image = image((*t)["index"].idx());
            uvSet.push_back((*t)["texCoord"].idx(0));
            mt.blend = j["alphaMode"].s == "BLEND";
            mt.mask = j["alphaMode"].s == "MASK";
            if (!mt.blend) mt.color[3] = 1;
            m.materials.push_back(mt);
        }
    }

    static Mat4 local(const Json& n) {
        if (n["matrix"].a.size() == 16) {
            Mat4 r;
            for (size_t i = 0; i < 16; i++) r.m[(i % 4) * 4 + i / 4] = n["matrix"][i].num();
            return r;
        }
        const Json &t = n["translation"], &r = n["rotation"], &s = n["scale"];
        return Mat4::translate(t[size_t(0)].num(), t[1].num(), t[2].num()) *
               Mat4::quat(r[size_t(0)].num(), r[1].num(), r[2].num(), r[3].num(1)) *
               Mat4::scale(s[size_t(0)].num(1), s[1].num(1), s[2].num(1));
    }
    void walk(int i, const Mat4& parent, int depth, std::vector<char>& seen) {
        if (i < 0 || size_t(i) >= seen.size() || seen[i] || depth > 1000) return;
        seen[i] = 1;
        const Json& n = g["nodes"][size_t(i)];
        world[i] = parent * local(n);
        for (auto& c : n["children"].a) walk(c.idx(), world[i], depth + 1, seen);
    }

    void primitive(const Json& pr, const std::string& name, const Mat4& w, const std::vector<Mat4>& joints,
                   const std::vector<int>& uvSet) {
        int mode = pr["mode"].idx(4);
        if (mode < 4) return;
        auto& ext = pr["extensions"];
        if (ext["KHR_draco_mesh_compression"]) throw LoadError("Este glTF usa compresión Draco, que Vyzua todavía no admite.");
        const Json& at = pr["attributes"];
        int n = 0;
        auto pos = accessor(at["POSITION"].idx(), n);
        if (n != 3 || pos.empty()) return;
        Mesh me;
        me.name = name;
        me.material = pr["material"].idx();
        me.verts.resize(pos.size() / 3);
        for (size_t i = 0; i < me.verts.size(); i++) me.verts[i].p = {float(pos[i * 3]), float(pos[i * 3 + 1]), float(pos[i * 3 + 2])};
        std::vector<double>().swap(pos);
        size_t nv = me.verts.size();
        auto nr = accessor(at["NORMAL"].idx(), n);
        if (n == 3 && nr.size() == nv * 3) {
            me.hasNormals = true;
            for (size_t i = 0; i < nv; i++) me.verts[i].n = {float(nr[i * 3]), float(nr[i * 3 + 1]), float(nr[i * 3 + 2])};
        }
        int set = me.material >= 0 && size_t(me.material) < uvSet.size() ? uvSet[me.material] : 0;
        n = 0;
        auto uv = accessor(at["TEXCOORD_" + std::to_string(set)].idx(), n);
        if (n == 2 && uv.size() == nv * 2)
            for (size_t i = 0; i < nv; i++) me.verts[i].u = float(uv[i * 2]), me.verts[i].v = float(uv[i * 2 + 1]);
        n = 0;
        auto col = accessor(at["COLOR_0"].idx(), n);
        if (n >= 3 && col.size() == nv * size_t(n)) {
            me.hasColor = true;
            for (size_t i = 0; i < nv; i++) {
                double* c = &col[i * n];
                me.verts[i].color = packColor(linearToSrgb(c[0]), linearToSrgb(c[1]), linearToSrgb(c[2]), n == 4 ? c[3] : 1);
            }
        }
        int nj = 0, nw = 0;
        std::vector<double> ji, jw;
        if (!joints.empty()) ji = accessor(at["JOINTS_0"].idx(), nj), jw = accessor(at["WEIGHTS_0"].idx(), nw);
        bool skinned = nj == 4 && nw == 4 && ji.size() == nv * 4 && jw.size() == nv * 4;
        for (size_t i = 0; i < nv; i++) {
            Mat4 s = w;
            if (skinned) {
                double sum = 0;
                for (auto& x : s.m) x = 0;
                for (int k = 0; k < 4; k++) {
                    size_t j = size_t(ji[i * 4 + k]);
                    double wt = jw[i * 4 + k];
                    if (j >= joints.size() || wt == 0) continue;
                    sum += wt;
                    for (int q = 0; q < 16; q++) s.m[q] += joints[j].m[q] * wt;
                }
                if (sum <= 0) s = w;
                else
                    for (auto& x : s.m) x /= sum;
            }
            me.verts[i].p = s.point(me.verts[i].p);
            me.verts[i].n = s.normal(me.verts[i].n);
        }
        std::vector<uint32_t> ix;
        if (pr["indices"]) {
            auto d = accessor(pr["indices"].idx(), n);
            ix.resize(d.size());
            for (size_t i = 0; i < d.size(); i++) ix[i] = uint32_t(d[i]);
        } else {
            ix.resize(nv);
            for (size_t i = 0; i < nv; i++) ix[i] = uint32_t(i);
        }
        if (mode == 4) me.idx = std::move(ix);
        else
            for (size_t i = 2; i < ix.size(); i++) {
                uint32_t a = mode == 6 ? ix[0] : ix[i - 2];
                bool flip = mode == 5 && i % 2;
                me.idx.insert(me.idx.end(), {a, ix[flip ? i : i - 1], ix[flip ? i - 1 : i]});
            }
        m.meshes.push_back(std::move(me));
    }

    void run(const Bytes& b) {
        std::string_view js(reinterpret_cast<const char*>(b.data()), b.size());
        Bytes bin;
        bool glb = b.size() >= 20 && !memcmp(b.data(), "glTF", 4);
        if (glb) {
            uint32_t ver;
            memcpy(&ver, b.data() + 4, 4);
            if (ver < 2) throw LoadError("Es un glTF 1.0; Vyzua solo admite glTF 2.0.");
            js = {};
            for (size_t at = 12; at + 8 <= b.size();) {
                uint32_t len, type;
                memcpy(&len, b.data() + at, 4);
                memcpy(&type, b.data() + at + 4, 4);
                at += 8;
                if (len > b.size() - at) throw LoadError("El GLB está incompleto.");
                if (type == 0x4E4F534A && js.empty()) js = {reinterpret_cast<const char*>(b.data() + at), len};
                else if (type == 0x004E4942 && bin.empty()) bin.assign(b.data() + at, b.data() + at + len);
                at += (size_t(len) + 3) & ~size_t(3);
            }
        }
        if (js.substr(0, 3) == "\xEF\xBB\xBF") js.remove_prefix(3);
        Parser ps{js.data(), js.data() + js.size()};
        g = ps.val();
        for (auto& e : g["extensionsRequired"].a)
            if (e.s == "EXT_meshopt_compression" || e.s == "KHR_meshopt_compression")
                throw LoadError("Este glTF usa compresión meshopt, que Vyzua todavía no admite.");
        for (auto& j : g["buffers"].a) buffers.push_back(j["uri"] ? uri(j["uri"].s) : std::move(bin));
        std::vector<int> uvSet;
        materials(uvSet);

        const Json& nodes = g["nodes"];
        size_t nn = nodes.a.size();
        world.resize(nn);
        std::vector<char> seen(nn);
        const Json& scene = g["scenes"][size_t(g["scene"].idx(0))];
        if (scene)
            for (auto& r : scene["nodes"].a) walk(r.idx(), {}, 0, seen);
        else
            for (size_t i = 0; i < nn; i++) walk(int(i), {}, 0, seen);

        auto emit = [&](const Json& mesh, std::string name, const Mat4& w, const std::vector<Mat4>& joints) {
            if (name.empty()) name = mesh["name"].s;
            size_t np = mesh["primitives"].a.size();
            for (size_t i = 0; i < np; i++) {
                const Json& pr = mesh["primitives"][i];
                int mt = pr["material"].idx();
                std::string sub = name;
                if (np > 1) {
                    std::string mn = mt >= 0 && size_t(mt) < m.materials.size() ? m.materials[mt].name : "";
                    sub += " · " + (mn.empty() ? std::to_string(i + 1) : mn);
                }
                primitive(pr, sub, w, joints, uvSet);
            }
        };
        for (size_t i = 0; i < nn; i++) {
            const Json& n = nodes[i];
            if (!seen[i] || !n["mesh"]) continue;
            std::vector<Mat4> joints;
            if (n["skin"]) {
                const Json& sk = g["skins"][size_t(n["skin"].idx(0))];
                int k = 0;
                auto ibm = accessor(sk["inverseBindMatrices"].idx(), k);
                for (size_t j = 0; j < sk["joints"].a.size(); j++) {
                    int node = sk["joints"][j].idx();
                    Mat4 inv;
                    if (k == 16 && ibm.size() >= (j + 1) * 16)
                        for (size_t q = 0; q < 16; q++) inv.m[(q % 4) * 4 + q / 4] = ibm[j * 16 + q];
                    joints.push_back(node >= 0 && size_t(node) < nn ? world[node] * inv : inv);
                }
            }
            emit(g["meshes"][size_t(n["mesh"].idx(0))], n["name"].s, world[i], joints);
        }
        if (!nn)
            for (auto& me : g["meshes"].a) emit(me, "", {}, {});
    }
};

}  // namespace

void loadGltf(const Bytes& b, const std::wstring& dir, Model& m) {
    Loader l{m, dir};
    l.run(b);
}

}  // namespace vz
