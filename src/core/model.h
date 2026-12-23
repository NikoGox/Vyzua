// Vyzua - estructuras de datos del modelo y utilidades comunes a todos los lectores.
#pragma once
#include <array>
#include <cfloat>
#include <cstdint>
#include <cmath>
#include <charconv>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace vz {

struct V3 {
    float x = 0, y = 0, z = 0;
};
inline V3 operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline V3 operator*(V3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
inline float dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline V3 cross(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
inline float length(V3 a) { return std::sqrt(dot(a, a)); }
inline V3 normalize(V3 a) {
    float l = length(a);
    return l > 0 ? a * (1.0f / l) : V3{0, 0, 0};
}

// Matriz 4x4 por filas, convencion de vector columna (p' = M * p).
struct Mat4 {
    double m[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    V3 point(V3 p) const;
    V3 dir(V3 p) const;            // solo la parte 3x3
    V3 normal(V3 n) const;         // cofactores: correcto con escala no uniforme
    static Mat4 translate(double x, double y, double z);
    static Mat4 scale(double x, double y, double z);
    static Mat4 rotate(int axis, double degrees);
    static Mat4 quat(double x, double y, double z, double w);
    Mat4 inverse() const;          // afin
};
Mat4 operator*(const Mat4& a, const Mat4& b);

struct Vertex {
    V3 p, n;
    float u = 0, v = 0;
    uint32_t color = 0xFFFFFFFF;   // RGBA8 (R en el byte bajo), sRGB
};

struct Material {
    std::string name;
    float color[4] = {0.8f, 0.8f, 0.8f, 1};  // sRGB
    int image = -1;
    bool blend = false;            // transparencia real
    bool mask = false;             // recorte por alfa
};

struct Image {
    std::wstring path;             // archivo externo, o
    std::vector<uint8_t> bytes;    // archivo incrustado
    int w = 0, h = 0;
    std::vector<uint8_t> rgba;     // resultado de decodeImages()
};

struct Mesh {
    std::string name;
    std::vector<Vertex> verts;
    std::vector<uint32_t> idx;
    int material = -1;
    bool hasNormals = false, hasColor = false;
};

struct Model {
    std::string format;
    std::vector<Mesh> meshes;
    std::vector<Material> materials;
    std::vector<Image> images;
    bool zUp = false;
    // Calculado por finalize():
    V3 mn, mx;
    size_t triangles = 0, vertices = 0;
    bool hasColorInfo = false;     // tiene texturas, colores o materiales distinguibles
};

// Error con mensaje para el usuario (UTF-8).
struct LoadError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

using Bytes = std::vector<uint8_t>;

// --- API principal ---
bool loadModel(const std::wstring& path, Model& out, std::wstring& error);
void decodeImages(Model& m, int maxSize);
bool isSupported(const std::wstring& path);
extern const wchar_t* const kExtensions[9];

// Piezas conectadas: color por vertice de cada malla; devuelve el numero de piezas.
size_t pieceColors(const Model& m, std::vector<std::vector<uint32_t>>& out);
uint32_t paletteColor(size_t i);

// --- Utilidades para los lectores ---
Bytes readFile(const std::wstring& path);
bool fileExists(const std::wstring& path);
std::wstring toWide(std::string_view s);
std::string toUtf8(std::wstring_view s);
std::wstring dirOf(const std::wstring& path);        // con barra final
std::wstring extOf(const std::wstring& path);        // en minusculas, con punto
std::wstring findSibling(const std::wstring& dir, std::string rel);  // "" si no existe
int addImageFile(Model& m, const std::wstring& dir, const std::string& rel);  // -1 si no existe
void triangulate(const V3* p, int n, std::vector<int>& out);
uint32_t packColor(double r, double g, double b, double a = 1);
double linearToSrgb(double c);
bool inflateRaw(const uint8_t* in, size_t n, Bytes& out, size_t sizeHint);
bool inflateZlib(const uint8_t* in, size_t n, Bytes& out, size_t sizeHint);
Bytes base64(std::string_view s);

// Recorre texto separado por espacios sin copiar.
struct Scanner {
    const char *p, *e;
    explicit Scanner(std::string_view s) : p(s.data()), e(s.data() + s.size()) {}
    void skip() {
        while (p < e && (unsigned char)*p <= ' ') ++p;
    }
    bool done() {
        skip();
        return p >= e;
    }
    std::string_view word() {
        skip();
        const char* s = p;
        while (p < e && (unsigned char)*p > ' ') ++p;
        return {s, size_t(p - s)};
    }
    bool num(double& v) {
        skip();
        if (p < e && *p == '+') ++p;
        auto r = std::from_chars(p, e, v);
        if (r.ptr == p) return false;
        p = r.ptr;
        return true;
    }
    bool num(float& v) {
        double d;
        if (!num(d)) return false;
        v = float(d);
        return true;
    }
    bool integer(int64_t& v) {
        skip();
        if (p < e && *p == '+') ++p;
        auto r = std::from_chars(p, e, v);
        if (r.ptr == p) return false;
        p = r.ptr;
        return true;
    }
};

// --- Lectores ---
void loadObj(const Bytes&, const std::wstring& dir, Model&);
void loadStl(const Bytes&, Model&);
void loadPly(const Bytes&, Model&);
void loadOff(const Bytes&, Model&);
void loadGltf(const Bytes&, const std::wstring& dir, Model&);
void load3mf(const Bytes&, Model&);
void loadFbx(const Bytes&, const std::wstring& dir, Model&);
void loadDae(const Bytes&, const std::wstring& dir, Model&);

}  // namespace vz
