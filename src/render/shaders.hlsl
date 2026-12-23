// Vyzua - todos los sombreadores. Cada punto de entrada se compila aparte con fxc.
cbuffer Frame : register(b0) {
    row_major float4x4 viewProj;
    float4 eye;        // xyz
    float4 camRight;   // ejes de la camara en el mundo
    float4 camUp;
    float4 camBack;
    float4 bgTop, bgBottom;
    float4 grid;       // xyz = centro, w = radio
    float4 gridColor;
    float4 area;       // xy = origen en px, z = radio del modelo
    float4 view;       // xy = tamano en px, z = grosor de linea en px, w = paso de la cuadricula
};
cbuffer Object : register(b1) {
    float4 baseColor;  // sRGB
    int mode;          // 0 original, 1 color de malla, 2 color de pieza, 3 normales, 5 estudio, 6 estudio con colores del modelo
    int useTexture;
    int useAlpha;      // 0 no, 1 recorte, 2 mezcla
    int wire;          // 0 no, 1 solido + malla, 2 solo malla
    float highlight;
    int material;      // estudio: 0 plastico, 1 metal, 2 semitransparente
    int layer;         // 0 normal, 1 absorcion (cada capa del material transparente), 2 reflejo en el suelo
    float pad;
};
Texture2D tex : register(t0);
SamplerState samp : register(s0);

struct VIn {
    float3 p : POSITION;
    float3 n : NORMAL;
    float2 uv : TEXCOORD0;
    float4 c : COLOR0;
    float4 piece : COLOR1;
};
struct V2P {
    float4 pos : SV_Position;
    float3 wp : TEXCOORD1;
    float3 n : NORMAL;
    float2 uv : TEXCOORD0;
    float4 c : COLOR0;
};
struct WireP {
    V2P v;
    noperspective float3 edge : TEXCOORD2;
    nointerpolation float fade : TEXCOORD3;
};

V2P vsMain(VIn i) {
    V2P o;
    if (layer == 2) {   // copia reflejada bajo el suelo
        i.p.y = 2 * grid.y - i.p.y;
        i.n.y = -i.n.y;
    }
    o.pos = mul(viewProj, float4(i.p, 1));
    o.wp = i.p;
    o.n = i.n;
    o.uv = i.uv;
    o.c = mode == 2 ? i.piece : i.c;
    return o;
}

// Distancia en pixeles a cada arista, para lineas suaves de grosor constante.
[maxvertexcount(3)]
void gsWire(triangle V2P t[3], inout TriangleStream<WireP> s) {
    WireP o;
    float3 h = 1e4;
    o.fade = 1;
    if (t[0].pos.w > 0 && t[1].pos.w > 0 && t[2].pos.w > 0) {
        float2 a = t[0].pos.xy / t[0].pos.w * view.xy * 0.5;
        float2 b = t[1].pos.xy / t[1].pos.w * view.xy * 0.5;
        float2 c = t[2].pos.xy / t[2].pos.w * view.xy * 0.5;
        float area = abs((b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x));
        h = area / max(float3(length(c - b), length(c - a), length(b - a)), 1e-4);
        // En mallas muy densas las lineas se atenuan para que no lo tapen todo.
        o.fade = saturate((max(h.x, max(h.y, h.z)) - 1.0) / (7.0 * view.z));
    }
    [unroll] for (int i = 0; i < 3; i++) {
        o.v = t[i];
        o.edge = float3(i == 0 ? h.x : 0, i == 1 ? h.y : 0, i == 2 ? h.z : 0);
        s.Append(o);
    }
}

float3 toLinear(float3 c) { return pow(saturate(c), 2.2); }
float3 toSrgb(float3 c) { return pow(saturate(c), 1 / 2.2); }

float3 background(float y) {
    return lerp(bgTop.rgb, bgBottom.rgb, smoothstep(0, 1, (y - area.y) / view.y));
}

// ---- estudio fotografico: entorno procedural que gira con la camara, visible en los reflejos ----
float softbox(float3 d, float3 c, float2 half_, float rough) {
    c = normalize(c);
    float3 r = normalize(cross(float3(0, 1, 0.001), c)), u = cross(c, r);
    float t = dot(d, c);
    float2 p = abs(float2(dot(d, r), dot(d, u))) / max(t, 1e-3);
    float soft = 0.02 + rough * 0.8;
    float2 m = 1 - smoothstep(half_ - soft, half_ + soft, p);
    return t > 0 ? m.x * m.y : 0;
}
float3 studio(float3 d, float rough) {
    float k = 0.12 + rough * 0.6;
    float3 e = lerp(material == 1 ? float3(0.27, 0.27, 0.29) : float3(0.10, 0.10, 0.11), float3(0.50, 0.52, 0.56), smoothstep(-k, k, d.y));
    e = lerp(e, float3(0.24, 0.25, 0.28), smoothstep(0.15, 0.9, d.y));
    e += softbox(d, float3(-0.75, 0.75, 0.65), float2(0.55, 0.42), rough) * float3(3.3, 3.2, 3.05);
    e += softbox(d, float3(1.0, 0.18, 0.35), float2(0.16, 0.85), rough) * float3(1.9, 2.05, 2.3);
    e += softbox(d, float3(0.1, 1.0, -0.35), float2(0.9, 0.28), rough) * 2.0;
    e += softbox(d, float3(-1.0, 0.1, -0.45), float2(0.14, 0.8), rough) * 1.6;
    return e;
}
float3 shoulder(float3 c) {   // comprime solo las luces altas: el color elegido se respeta
    return c < 0.75 ? c : 0.75 + 0.25 * (1 - exp((0.75 - c) / 0.25));
}
float4 shadeStudio(float3 albedo, float3 n, float3 v) {
    float3 right = camRight.xyz, back = normalize(cross(right, float3(0, 1, 0)));
    float3 r = reflect(-v, n);
    float3 rs = float3(dot(r, right), r.y, dot(r, back)), ns = float3(dot(n, right), n.y, dot(n, back));
    float nv = saturate(dot(n, v));
    float rough = material == 1 ? 0.13 : material == 2 ? 0.03 : 0.16;
    float3 f0 = material == 1 ? max(albedo, 0.03) : 0.045;
    // Aproximacion analitica de la BRDF del entorno (Karis).
    float4 q = rough * float4(-1, -0.0275, -0.572, 0.022) + float4(1, 0.0425, 1.04, -0.04);
    float a = min(q.x * q.x, exp2(-9.28 * nv)) * q.x + q.y;
    float2 ab = float2(-1.04, 1.04) * a + q.zw;
    float3 spec = studio(rs, rough) * (f0 * ab.x + ab.y);
    float key = saturate(dot(ns, normalize(float3(-0.75, 0.75, 0.65))));
    float side = saturate(dot(ns, normalize(float3(1.0, 0.18, 0.35))));
    float3 light = key * 0.72 + side * float3(0.17, 0.19, 0.22) + lerp(0.10, 0.27, 0.5 + 0.5 * n.y);
    float4 o = float4(shoulder(albedo * light + spec), 1);
    if (material == 1) o.rgb = shoulder(spec * 1.15);
    if (material == 2) {
        o.rgb = shoulder(albedo * (light * 0.75 + 0.30) + spec * 1.5);
        o.a = saturate(0.26 + 0.40 * pow(1 - nv, 3) + max(spec.r, max(spec.g, spec.b)) * 1.2);
    }
    return o;
}

float4 shade(V2P i) {
    float3 n = normalize(i.n + float3(0, 1e-9, 0));
    float3 v = normalize(eye.xyz - i.wp);
    if (dot(n, v) < 0) n = -n;   // siempre a dos caras: hay muchos modelos con caras invertidas
    float4 c = baseColor;
    if (mode == 0 || mode == 6) {
        c *= i.c;
        if (useTexture) {
            float4 t = tex.Sample(samp, i.uv);   // ya en lineal
            c.rgb = toSrgb(t.rgb) * c.rgb;
            c.a *= t.a;
        }
        if (useAlpha == 1) clip(c.a - 0.5);
        if (useAlpha != 2) c.a = 1;
    } else if (mode == 2) {
        c = float4(i.c.rgb, 1);
    } else if (mode == 3) {
        c = float4(n * 0.5 + 0.5, 1);
    }
    float3 albedo = toLinear(c.rgb);
    if (mode >= 5) {
        float4 s = shadeStudio(albedo, n, v);
        s.rgb = lerp(s.rgb, float3(0.10, 0.45, 1.0), highlight * 0.6 * pow(1 - saturate(dot(n, v)), 2));
        c = float4(toSrgb(s.rgb), s.a);
    } else {
    float3 nv = float3(dot(n, camRight.xyz), dot(n, camUp.xyz), dot(n, camBack.xyz));
    float key = saturate(dot(nv, normalize(float3(-0.45, 0.75, 0.65))));
    float fill = saturate(dot(nv, normalize(float3(0.85, 0.05, 0.45))));
    float sky = 0.5 + 0.5 * n.y;
    float3 light = key * float3(0.86, 0.84, 0.80) + fill * float3(0.16, 0.18, 0.22) + lerp(0.13, 0.30, sky);
    float3 hv = normalize(normalize(float3(-0.45, 0.75, 0.65)) + float3(0, 0, 1));
    float spec = pow(saturate(dot(nv, hv)), 42) * 0.10;
    float rim = pow(1 - saturate(nv.z), 4) * 0.07;
    float3 col = mode == 3 ? albedo * (0.55 + 0.45 * key) : albedo * light + spec + rim;
    col = lerp(col, float3(0.10, 0.45, 1.0), highlight * (0.20 + 0.5 * pow(1 - saturate(nv.z), 2)));
    c.rgb = toSrgb(col);
    }
    return c;
}

float4 psMain(V2P i) : SV_Target {
    if (layer == 1) {   // cada superficie atravesada tine lo que hay detras; no depende del orden
        float3 t = lerp(1, max(i.c.rgb * baseColor.rgb, 0.12), 0.24);
        if (mode == 5) t = lerp(1, max(baseColor.rgb, 0.12), 0.24);
        return float4(t, 1);
    }
    float4 c = shade(i);
    if (layer == 2) {
        float f = 0.34 * exp((i.wp.y - grid.y) / (area.z * 0.5)) * (material == 2 ? 0.6 : 1);
        return float4(lerp(background(i.pos.y), c.rgb, f), 1);
    }
    return float4(c.rgb * c.a, c.a);   // alfa premultiplicado
}

float4 psWire(WireP i) : SV_Target {
    float4 c = shade(i.v);
    float d = min(i.edge.x, min(i.edge.y, i.edge.z));
    float a = saturate(view.z * 0.5 + 0.5 - d);
    if (wire == 2) {
        clip(a - 0.05);
        return float4(c.rgb, a);       // alfa a cobertura
    }
    float lum = dot(c.rgb, float3(0.3, 0.6, 0.1));
    float3 ink = lum > 0.28 ? c.rgb * 0.18 : lerp(c.rgb, 1, 0.55);
    c.rgb = lerp(c.rgb, ink, a * i.fade * 0.85);
    c.a = max(c.a, a * i.fade * 0.85);
    return float4(c.rgb * c.a, c.a);
}

// ---- fondo degradado ----
struct Bg {
    float4 pos : SV_Position;
    float2 t : TEXCOORD0;
};
Bg vsBack(uint id : SV_VertexID) {
    Bg o;
    float2 p = float2((id << 1) & 2, id & 2);
    o.pos = float4(p * float2(2, -2) + float2(-1, 1), 1, 1);
    o.t = p;
    return o;
}
float4 psBack(Bg i) : SV_Target {
    float3 c = background(i.pos.y);
    float noise = frac(sin(dot(i.pos.xy, float2(12.9898, 78.233))) * 43758.5453) - 0.5;
    return float4(c + noise / 255, 1);
}

// ---- cuadricula del suelo ----
struct Gr {
    float4 pos : SV_Position;
    float3 wp : TEXCOORD0;
};
Gr vsGrid(uint id : SV_VertexID) {
    static const float2 q[6] = {float2(-1, -1), float2(1, -1), float2(1, 1), float2(-1, -1), float2(1, 1), float2(-1, 1)};
    Gr o;
    o.wp = grid.xyz + float3(q[id].x, 0, q[id].y) * grid.w;
    o.pos = mul(viewProj, float4(o.wp, 1));
    return o;
}
float lines(float2 p, float step, float width) {
    float2 u = p / step, w = fwidth(u);
    float2 g = abs(frac(u - 0.5) - 0.5) / max(w, 1e-6);
    float a = saturate(width - min(g.x, g.y));
    return a * saturate(1.6 - 4 * max(w.x, w.y));   // evita el moire a lo lejos
}
float4 psGrid(Gr i) : SV_Target {
    float a = max(lines(i.wp.xz, view.w, 1) * 0.40, lines(i.wp.xz, view.w * 10, 1.3) * 0.85);
    float r = length(i.wp.xz - grid.xz) / grid.w;
    a *= gridColor.a * saturate(1 - r) * saturate(1 - r);
    return float4(gridColor.rgb * a, a);
}
