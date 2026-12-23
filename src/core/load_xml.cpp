// Lectores basados en XML: 3MF (dentro de un zip) y COLLADA (.dae).
#include <algorithm>
#include <cstring>
#include <functional>
#include <map>
#include <memory>

#include "model.h"
#include "xml.h"

namespace vz {
namespace {

std::string_view text(const Bytes& b) { return {reinterpret_cast<const char*>(b.data()), b.size()}; }

// ---------------------------------------------------------------- ZIP

struct Zip {
    const Bytes& b;
    struct Entry {
        size_t off, packed, size;
        int method;
    };
    std::map<std::string, Entry> files;
    uint32_t u32(size_t i) const {
        uint32_t v = 0;
        if (i + 4 <= b.size()) memcpy(&v, b.data() + i, 4);
        return v;
    }
    uint64_t u64(size_t i) const { return u32(i) | uint64_t(u32(i + 4)) << 32; }
    uint32_t u16(size_t i) const { return u32(i) & 0xFFFF; }
    static std::string key(std::string s) {
        std::replace(s.begin(), s.end(), '\\', '/');
        for (auto& c : s) c = char(tolower((unsigned char)c));
        while (!s.empty() && s[0] == '/') s.erase(0, 1);
        return s;
    }
    explicit Zip(const Bytes& bytes) : b(bytes) {
        size_t n = b.size(), end = SIZE_MAX;
        for (size_t i = n < 22 ? 0 : n - 22, k = 0; n >= 22 && k < 66000; k++, i--) {
            if (u32(i) == 0x06054B50) {
                end = i;
                break;
            }
            if (!i) break;
        }
        if (end == SIZE_MAX) throw LoadError("El 3MF está dañado (no es un zip válido).");
        uint64_t count = u16(end + 10), at = u32(end + 16);
        if (end >= 20 && u32(end - 20) == 0x07064B50) {  // ZIP64
            size_t z = size_t(u64(end - 12));
            if (u32(z) == 0x06064B50) count = u64(z + 32), at = u64(z + 48);
        }
        for (uint64_t i = 0; i < count && at < n && u32(size_t(at)) == 0x02014B50; i++) {
            size_t a = size_t(at), nl = u16(a + 28), xl = u16(a + 30), cl = u16(a + 32);
            if (a + 46 + nl + xl > n) break;
            uint64_t packed = u32(a + 20), size = u32(a + 24), off = u32(a + 42);
            for (size_t x = a + 46 + nl, xe = x + xl; x + 4 <= xe; x += 4 + u16(x + 2))
                if (u16(x) == 1) {
                    size_t q = x + 4;
                    if (size == 0xFFFFFFFF) size = u64(q), q += 8;
                    if (packed == 0xFFFFFFFF) packed = u64(q), q += 8;
                    if (off == 0xFFFFFFFF) off = u64(q);
                }
            files[key(std::string(reinterpret_cast<const char*>(b.data() + a + 46), nl))] = {size_t(off), size_t(packed), size_t(size),
                                                                                            int(u16(a + 10))};
            at = a + 46 + nl + xl + cl;
        }
    }
    bool read(const std::string& name, Bytes& out) const {
        auto it = files.find(key(name));
        if (it == files.end()) return false;
        auto& e = it->second;
        size_t n = b.size();
        if (e.off > n || n - e.off < 30) return false;
        size_t d = e.off + 30 + u16(e.off + 26) + u16(e.off + 28);
        if (d > n || e.packed > n - d) return false;
        if (e.method == 0) {
            out.assign(b.data() + d, b.data() + d + e.packed);
            return true;
        }
        return e.method == 8 && inflateRaw(b.data() + d, e.packed, out, e.size);
    }
};

int64_t toInt(std::string_view s, int64_t d = -1) {
    std::from_chars(s.data(), s.data() + s.size(), d);
    return d;
}
double toNum(std::string_view s) {
    Scanner sc(s);
    double d = 0;
    sc.num(d);
    return d;
}
uint32_t hexColor(std::string_view s) {
    uint32_t v = 0xFFFFFF;
    if (s.size() >= 7) std::from_chars(s.data() + 1, s.data() + 7, v, 16);
    return packColor((v >> 16) / 255.0, (v >> 8 & 255) / 255.0, (v & 255) / 255.0);
}

struct Loader3mf {
    Zip zip;
    Model& m;
    struct Comp {
        std::string path;
        int64_t id;
        Mat4 t;
    };
    struct Object {
        Mesh mesh;
        std::vector<Comp> comps;
    };
    std::map<std::pair<std::string, int64_t>, Object> objects;
    std::map<std::string, bool> loaded;
    std::vector<Comp> build;
    size_t emitted = 0;

    static Mat4 matrix(std::string_view s) {
        Mat4 r;
        double v[12];
        Scanner sc(s);
        for (auto& x : v)
            if (!sc.num(x)) return r;
        for (int i = 0; i < 12; i++) r.m[(i % 3) * 4 + i / 3] = v[i];
        return r;
    }

    void file(const std::string& path, bool root) {
        if (loaded[path]) return;
        loaded[path] = true;
        Bytes data;
        if (!zip.read(path, data)) {
            if (root) throw LoadError("El 3MF no contiene un modelo legible.");
            return;
        }
        std::map<int64_t, std::vector<uint32_t>> colors;
        std::vector<uint32_t>* group = nullptr;
        Object* cur = nullptr;
        int64_t objPid = -1, objIdx = 0;
        Xml x(text(data));
        for (Xml::Kind k; (k = x.next()) != Xml::Eof;) {
            if (k == Xml::End) {
                if (x.name == "object") cur = nullptr;
                continue;
            }
            if (k != Xml::Start) continue;
            auto n = x.name;
            if (n == "vertex" && cur) {
                Vertex v;
                v.p = {float(toNum(x.attr("x"))), float(toNum(x.attr("y"))), float(toNum(x.attr("z")))};
                cur->mesh.verts.push_back(v);
            } else if (n == "triangle" && cur) {
                Mesh& me = cur->mesh;
                int64_t v[3] = {toInt(x.attr("v1")), toInt(x.attr("v2")), toInt(x.attr("v3"))};
                int64_t pid = toInt(x.attr("pid"), objPid), p1 = toInt(x.attr("p1"), objIdx);
                auto g = pid >= 0 ? colors.find(pid) : colors.end();
                if (g != colors.end() && p1 >= 0 && size_t(p1) < g->second.size()) {
                    int64_t ps[3] = {p1, toInt(x.attr("p2"), p1), toInt(x.attr("p3"), p1)};
                    me.hasColor = true;
                    for (int i = 0; i < 3; i++) {
                        if (v[i] < 0 || size_t(v[i]) >= me.verts.size()) v[i] = 0;
                        if (me.verts.empty()) break;
                        Vertex q = me.verts[size_t(v[i])];
                        q.color = g->second[size_t(ps[i]) < g->second.size() ? size_t(ps[i]) : size_t(p1)];
                        me.idx.push_back(uint32_t(me.verts.size()));
                        me.verts.push_back(q);
                    }
                } else
                    for (auto i : v) me.idx.push_back(uint32_t(i));
            } else if (n == "object") {
                cur = &objects[{path, toInt(x.attr("id"))}];
                cur->mesh.name = Xml::decode(x.attr("name"));
                objPid = toInt(x.attr("pid"));
                objIdx = toInt(x.attr("pindex"), 0);
            } else if (n == "component" && cur) {
                auto p = x.attr("path");
                cur->comps.push_back({p.empty() ? path : Zip::key(std::string(p)), toInt(x.attr("objectid")), matrix(x.attr("transform"))});
            } else if (n == "item" && root) {
                auto p = x.attr("path");
                build.push_back({p.empty() ? path : Zip::key(std::string(p)), toInt(x.attr("objectid")), matrix(x.attr("transform"))});
            } else if (n == "basematerials" || n == "colorgroup") {
                group = &colors[toInt(x.attr("id"))];
            } else if (n == "base" && group) {
                group->push_back(hexColor(x.attr("displaycolor")));
            } else if (n == "color" && group) {
                group->push_back(hexColor(x.attr("color")));
            }
        }
    }
    void emit(const Comp& c, const Mat4& parent, const std::string& name, int depth) {
        file(c.path, false);
        auto it = objects.find({c.path, c.id});
        if (it == objects.end() || depth > 32 || emitted > 20000) return;
        Mat4 t = parent * c.t;
        const Object& o = it->second;
        std::string nm = o.mesh.name.empty() ? name : o.mesh.name;
        if (!o.mesh.idx.empty()) {
            emitted++;
            Mesh me = o.mesh;
            me.name = nm;
            for (auto& v : me.verts) v.p = t.point(v.p);
            m.meshes.push_back(std::move(me));
        }
        for (auto& k : o.comps) emit(k, t, nm, depth + 1);
    }
    void run() {
        m.zUp = true;
        std::string root = "3d/3dmodel.model";
        Bytes rels;
        if (zip.read("_rels/.rels", rels)) {
            Xml x(text(rels));
            for (Xml::Kind k; (k = x.next()) != Xml::Eof;)
                if (k == Xml::Start && x.name == "Relationship" && x.attr("Type").find("3dmodel") != std::string_view::npos)
                    root = Zip::key(std::string(x.attr("Target")));
        }
        file(root, true);
        for (auto& c : build) emit(c, {}, "", 0);
        if (m.meshes.empty())
            for (auto& o : objects) emit({o.first.first, o.first.second, {}}, {}, "", 0);
    }
};

// ---------------------------------------------------------------- COLLADA

struct Node {
    std::string_view name, text;
    std::vector<std::pair<std::string_view, std::string_view>> attrs;
    std::vector<std::unique_ptr<Node>> kids;
    std::string_view attr(std::string_view n) const {
        for (auto& a : attrs)
            if (a.first == n) return a.second;
        return {};
    }
    const Node* child(std::string_view n) const {
        for (auto& k : kids)
            if (k->name == n) return k.get();
        return nullptr;
    }
    const Node* find(std::string_view n) const {  // descendiente
        for (auto& k : kids) {
            if (k->name == n) return k.get();
            if (auto r = k->find(n)) return r;
        }
        return nullptr;
    }
};

struct LoaderDae {
    const std::wstring& dir;
    Model& m;
    Node root;
    std::map<std::string_view, const Node*> ids;
    std::map<std::string_view, int> mats;

    const Node* ref(std::string_view url) const {
        if (!url.empty() && url[0] == '#') url.remove_prefix(1);
        auto it = ids.find(url);
        return it == ids.end() ? nullptr : it->second;
    }
    static std::vector<double> nums(const Node* n) {
        std::vector<double> r;
        if (!n) return r;
        Scanner sc(n->text);
        double d;
        while (sc.num(d)) r.push_back(d);
        return r;
    }
    int material(std::string_view id) {
        auto [it, isNew] = mats.try_emplace(id, -1);
        if (!isNew) return it->second;
        const Node* mt = ref(id);
        const Node* ie = mt ? mt->child("instance_effect") : nullptr;
        const Node* fx = ie ? ref(ie->attr("url")) : nullptr;
        if (!fx) return -1;
        Material out;
        out.name = Xml::decode(mt->attr("name").empty() ? id : mt->attr("name"));
        if (auto d = fx->find("diffuse")) {
            if (auto c = nums(d->child("color")); c.size() >= 3)
                for (int i = 0; i < 3; i++) out.color[i] = float(c[i]);
            if (auto t = d->child("texture")) {
                // textura -> sampler2D -> surface -> image (cualquier paso puede faltar)
                std::string_view name = t->attr("texture");
                std::function<const Node*(const Node&, std::string_view)> param = [&](const Node& n, std::string_view sid) -> const Node* {
                    for (auto& k : n.kids) {
                        if (k->name == "newparam" && k->attr("sid") == sid) return k.get();
                        if (auto r = param(*k, sid)) return r;
                    }
                    return nullptr;
                };
                auto trim = [](std::string_view s) { return Scanner(s).word(); };
                for (int i = 0; i < 3; i++) {
                    const Node* p = param(*fx, name);
                    if (!p) break;
                    if (auto s = p->find("source")) name = trim(s->text);
                    else if (auto f = p->find("init_from")) name = trim(f->text);
                    else if (auto g = p->find("instance_image")) name = g->attr("url").substr(1);
                }
                if (const Node* im = ref(name))
                    if (const Node* f = im->find("init_from")) {
                        const Node* r = f->child("ref");
                        std::string file = Xml::decode(r ? r->text : f->text);
                        file.erase(0, file.find_first_not_of(" \t\r\n") == file.npos ? 0 : file.find_first_not_of(" \t\r\n"));
                        if (file.rfind("file://", 0) == 0) file.erase(0, 7);
                        out.image = addImageFile(m, dir, file);
                        if (out.image >= 0) out.color[0] = out.color[1] = out.color[2] = 1;
                    }
            }
        }
        m.materials.push_back(out);
        return mats[id] = int(m.materials.size()) - 1;
    }

    struct Src {
        std::vector<double> v;
        size_t stride = 1;
    };
    Src source(std::string_view url) {
        Src s;
        const Node* n = ref(url);
        if (n && n->name == "vertices")
            for (auto& k : n->kids)
                if (k->name == "input" && k->attr("semantic") == "POSITION") {
                    n = ref(k->attr("source"));
                    break;
                }
        if (!n) return s;
        s.v = nums(n->child("float_array"));
        if (auto a = n->find("accessor")) s.stride = size_t(std::clamp<int64_t>(toInt(a->attr("stride"), 1), 1, 64));
        return s;
    }
    void geometry(const Node* geo, const Node* inst, const Mat4& t, const std::string& nodeName) {
        const Node* mesh = geo ? geo->child("mesh") : nullptr;
        if (!mesh) return;
        std::string name = nodeName.empty() ? Xml::decode(geo->attr("name")) : nodeName;
        size_t groups = 0;
        for (auto& k : mesh->kids) groups += k->name == "triangles" || k->name == "polylist" || k->name == "polygons";
        for (auto& k : mesh->kids) {
            bool tri = k->name == "triangles", pl = k->name == "polylist", pg = k->name == "polygons";
            if (!tri && !pl && !pg) continue;
            Mesh me;
            if (auto sym = k->attr("material"); !sym.empty()) {
                std::string_view target = sym;
                std::function<void(const Node&)> scan = [&](const Node& n) {
                    for (auto& c : n.kids) {
                        if (c->name == "instance_material" && c->attr("symbol") == sym) target = c->attr("target");
                        scan(*c);
                    }
                };
                scan(*inst);
                me.material = material(target);
            }
            me.name = name;
            if (groups > 1 && me.material >= 0) me.name += " · " + m.materials[me.material].name;
            Src pos, nrm, uv, col;
            size_t op = 0, on = 0, ou = 0, oc = 0, stride = 1;
            for (auto& i : k->kids) {
                if (i->name != "input") continue;
                auto sem = i->attr("semantic");
                size_t off = size_t(std::clamp<int64_t>(toInt(i->attr("offset"), 0), 0, 64));
                stride = std::max(stride, off + 1);
                if (sem == "VERTEX") {
                    pos = source(i->attr("source")), op = off;
                    if (const Node* vs = ref(i->attr("source")))  // normales declaradas en <vertices>
                        for (auto& q : vs->kids)
                            if (q->attr("semantic") == "NORMAL" && nrm.v.empty()) nrm = source(q->attr("source")), on = off;
                } else if (sem == "NORMAL") nrm = source(i->attr("source")), on = off;
                else if (sem == "TEXCOORD" && uv.v.empty()) uv = source(i->attr("source")), ou = off;
                else if (sem == "COLOR" && col.v.empty()) col = source(i->attr("source")), oc = off;
            }
            if (pos.stride < 3) continue;
            me.hasNormals = !nrm.v.empty();
            me.hasColor = col.stride >= 3 && !col.v.empty();
            std::vector<V3> pts;
            std::vector<int> tris;
            auto poly = [&](const std::vector<double>& p, size_t at, size_t n) {
                uint32_t base = uint32_t(me.verts.size());
                pts.clear();
                for (size_t i = 0; i < n; i++) {
                    const double* q = &p[at + i * stride];
                    auto get = [&](const Src& s, size_t off, size_t c) {
                        double ix = q[off] * double(s.stride) + double(c);
                        return ix >= 0 && ix < double(s.v.size()) ? s.v[size_t(ix)] : 0.0;
                    };
                    Vertex v;
                    v.p = t.point({float(get(pos, op, 0)), float(get(pos, op, 1)), float(get(pos, op, 2))});
                    if (me.hasNormals) v.n = t.normal({float(get(nrm, on, 0)), float(get(nrm, on, 1)), float(get(nrm, on, 2))});
                    if (uv.stride >= 2) v.u = float(get(uv, ou, 0)), v.v = float(1 - get(uv, ou, 1));
                    if (me.hasColor) v.color = packColor(get(col, oc, 0), get(col, oc, 1), get(col, oc, 2));
                    pts.push_back(v.p);
                    me.verts.push_back(v);
                }
                triangulate(pts.data(), int(n), tris);
                for (int i : tris) me.idx.push_back(base + uint32_t(i));
            };
            if (pg) {
                for (auto& p : k->kids)
                    if (p->name == "p") {
                        auto v = nums(p.get());
                        poly(v, 0, v.size() / stride);
                    }
            } else {
                auto p = nums(k->child("p"));
                auto vc = pl ? nums(k->child("vcount")) : std::vector<double>{};
                size_t total = p.size() / stride;
                if (tri)
                    for (size_t i = 0; i + 3 <= total; i += 3) poly(p, i * stride, 3);
                else {
                    size_t at = 0;
                    for (double c : vc) {
                        if (c < 0 || c > double(total - at)) break;
                        poly(p, at * stride, size_t(c));
                        at += size_t(c);
                    }
                }
            }
            m.meshes.push_back(std::move(me));
        }
    }
    void node(const Node& n, Mat4 t, int depth) {
        if (depth > 256 || m.meshes.size() > 50000) return;
        std::string name = Xml::decode(n.attr("name"));
        for (auto& k : n.kids) {
            auto v = k->name == "matrix" || k->name == "translate" || k->name == "rotate" || k->name == "scale" ? nums(k.get())
                                                                                                                  : std::vector<double>{};
            if (k->name == "matrix" && v.size() == 16) {
                Mat4 q;
                std::copy(v.begin(), v.end(), q.m);
                t = t * q;
            } else if (k->name == "translate" && v.size() == 3) t = t * Mat4::translate(v[0], v[1], v[2]);
            else if (k->name == "scale" && v.size() == 3) t = t * Mat4::scale(v[0], v[1], v[2]);
            else if (k->name == "rotate" && v.size() == 4) {
                double l = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]), a = v[3] * 3.14159265358979 / 360;
                if (l > 0) t = t * Mat4::quat(v[0] / l * sin(a), v[1] / l * sin(a), v[2] / l * sin(a), cos(a));
            } else if (k->name == "instance_geometry") geometry(ref(k->attr("url")), k.get(), t, name);
            else if (k->name == "instance_controller") {
                const Node* c = ref(k->attr("url"));
                const Node* skin = c ? c->child("skin") : nullptr;
                if (!skin) continue;
                Mat4 bind;
                if (auto b = nums(skin->child("bind_shape_matrix")); b.size() == 16) std::copy(b.begin(), b.end(), bind.m);
                geometry(ref(skin->attr("source")), k.get(), t * bind, name);
            } else if (k->name == "instance_node") {
                if (auto r = ref(k->attr("url"))) node(*r, t, depth + 1);
            } else if (k->name == "node") node(*k, t, depth + 1);
        }
    }
    void run(const Bytes& b) {
        Xml x(text(b));
        std::vector<Node*> stack{&root};
        for (Xml::Kind k; (k = x.next()) != Xml::Eof;) {
            if (k == Xml::Start) {
                if (stack.size() > 500) throw LoadError("El DAE está dañado.");
                auto n = std::make_unique<Node>();
                n->name = x.name;
                n->attrs = x.attrs;
                Node* raw = n.get();
                stack.back()->kids.push_back(std::move(n));
                stack.push_back(raw);
                if (auto id = raw->attr("id"); !id.empty()) ids.emplace(id, raw);
            } else if (k == Xml::End) {
                if (stack.size() > 1) stack.pop_back();
            } else if (stack.back()->text.empty()) stack.back()->text = x.text;
        }
        const Node* up = root.find("up_axis");
        m.zUp = up && up->text.find("Z_UP") != std::string_view::npos;
        const Node* sc = root.find("scene");
        const Node* iv = sc ? sc->child("instance_visual_scene") : nullptr;
        const Node* vs = iv ? ref(iv->attr("url")) : root.find("visual_scene");
        if (vs) node(*vs, {}, 0);
        if (m.meshes.empty())
            if (auto lib = root.find("library_geometries"))
                for (auto& g : lib->kids) geometry(g.get(), g.get(), {}, "");
    }
};

}  // namespace

void load3mf(const Bytes& b, Model& m) {
    Loader3mf l{Zip(b), m};
    l.run();
}
void loadDae(const Bytes& b, const std::wstring& dir, Model& m) {
    LoaderDae l{dir, m};
    l.run(b);
}

}  // namespace vz
