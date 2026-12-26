"""Prueba el explorador de carpetas de la ventana. Uso: browser_test.py <exe> <carpeta_modelos> <salida>
Cierra antes Vyzua: solo hay una ventana y la prueba necesita la suya.
Solo toca la ventana del proceso que lanza; no mueve el raton del usuario."""
import ctypes as C, subprocess, sys, time
from ctypes import wintypes as W
from PIL import Image
u, g = C.windll.user32, C.windll.gdi32
u.SetProcessDpiAwarenessContext(C.c_void_p(-4))
for f in (u.GetDC, u.FindWindowExW, g.CreateCompatibleDC, g.CreateCompatibleBitmap, g.SelectObject): f.restype = C.c_void_p
u.SendMessageW.argtypes = u.PostMessageW.argtypes = [C.c_void_p, C.c_uint, C.c_size_t, C.c_ssize_t]
u.FindWindowExW.argtypes = [C.c_void_p, C.c_void_p, C.c_wchar_p, C.c_wchar_p]
g.SelectObject.argtypes = [C.c_void_p, C.c_void_p]; g.CreateCompatibleBitmap.argtypes = [C.c_void_p, C.c_int, C.c_int]; g.CreateCompatibleDC.argtypes = [C.c_void_p]
u.PrintWindow.argtypes = [C.c_void_p, C.c_void_p, C.c_uint]; g.GetDIBits.argtypes = [C.c_void_p, C.c_void_p, C.c_uint, C.c_uint, C.c_void_p, C.c_void_p, C.c_uint]
u.GetWindowThreadProcessId.argtypes = [C.c_void_p, C.c_void_p]; u.GetClientRect.argtypes = [C.c_void_p, C.c_void_p]; u.GetDpiForWindow.argtypes = [C.c_void_p]; u.IsWindowVisible.argtypes = [C.c_void_p]
exe, models, out = sys.argv[1:4]
F = lambda n: f"{models}\\{n}"
p = subprocess.Popen([exe, F("obj_simple.obj")])

def windows(parent, cls):
    h = None
    while True:
        h = u.FindWindowExW(parent, h, cls, None)
        if not h: return
        yield h
def main():
    for h in windows(None, "VyzuaMain"):
        pid = W.DWORD(); u.GetWindowThreadProcessId(h, C.byref(pid))
        if pid.value == p.pid: return h
def shot(name, top=None):
    if not top: time.sleep(0.6)
    top = top or globals()['top']
    if u.IsIconic(C.c_void_p(top)): u.ShowWindow(C.c_void_p(top), 4); time.sleep(0.5)  # minimizada desde fuera
    r = W.RECT(); u.GetClientRect(top, C.byref(r)); w, h = r.right, r.bottom
    s = u.GetDC(None); dc = g.CreateCompatibleDC(s); b = g.CreateCompatibleBitmap(s, w, h); o = g.SelectObject(dc, b)
    u.PrintWindow(top, dc, 3); g.SelectObject(dc, o)
    hdr = (C.c_uint32 * 10)(40, w, C.c_uint32(-h).value, 1 | 32 << 16); buf = C.create_string_buffer(w * h * 4)
    g.GetDIBits(dc, b, 0, h, buf, hdr, 0)
    Image.frombuffer("RGB", (w, h), buf, "raw", "BGRX", 0, 1).save(f"{out}\\ui_{name}.png")
view = lambda: next(h for h in windows(top, "VyzuaViewer") if u.IsWindowVisible(h))
def click(h, x, y, up=True):
    k = u.GetDpiForWindow(h) / 96; l = int(y * k) << 16 | int(x * k)
    u.SendMessageW(h, 0x201, 1, l)
    if up: u.SendMessageW(h, 0x202, 0, l)
def size(h):
    r = W.RECT(); u.GetClientRect(h, C.byref(r)); k = u.GetDpiForWindow(h) / 96
    return r.right / k, r.bottom / k
try:
    for _ in range(100):
        top = main()
        if top: break
        time.sleep(0.05)
    global_ok = []
    def check(name, ok): global_ok.append(bool(ok)); print("ok   " if ok else "FALLO", name)
    title = lambda: (lambda b: (u.GetWindowTextW(C.c_void_p(top), b, 999), b.value)[1])(C.create_unicode_buffer(999))
    u.SetWindowPos(C.c_void_p(top), None, -6000, 0, 0, 0, 0x15)  # fuera de la pantalla: no molesta ni recibe el raton
    time.sleep(3)
    br = next(windows(top, "VyzuaBrowser")); ed = next(windows(br, "Edit"))
    def addr():
        b = C.create_unicode_buffer(4096); u.SendMessageW(ed, 0x0D, 4096, C.addressof(b)); return b.value
    def nav(text):
        b = C.create_unicode_buffer(text); u.SendMessageW(ed, 0x0C, 0, C.addressof(b)); u.PostMessageW(ed, 0x100, 13, 0); time.sleep(0.8)
    btn = lambda i: (click(br, 8 + 32 * i + 16, 24), time.sleep(0.8))
    n_tabs = lambda: sum(1 for _ in windows(top, "VyzuaViewer"))
    check("muestra la carpeta del modelo", addr().lower() == models.lower()); shot("b1_carpeta")
    # paredes: arrastrar la vertical y la horizontal, y doble clic para volver
    def rect(h):
        r = W.RECT(); u.GetWindowRect(C.c_void_p(h), C.byref(r)); k = u.GetDpiForWindow(h) / 96
        return r.left / k, r.top / k, (r.right - r.left) / k, (r.bottom - r.top) / k
    def wall(x, y, dx, dy):
        h = view(); k = u.GetDpiForWindow(h) / 96; L = lambda a, b: int(b * k) << 16 | int(a * k)
        u.SendMessageW(h, 0x201, 1, L(x, y))
        for s in range(1, 6): u.SendMessageW(h, 0x200, 1, L(x + dx * s / 5, y + dy * s / 5)); time.sleep(0.05)
        shot("w_arrastre") if dx else None
        u.SendMessageW(h, 0x202, 0, L(x + dx, y + dy)); time.sleep(0.4)
    def edges():
        b, v = rect(br), rect(view()); return b[0] - v[0], b[1] - v[1], b[2], b[3]
    near = lambda a, b: abs(a - b) <= 2
    e0 = edges(); wall(e0[0], 200, -120, 0); e1 = edges(); check("pared vertical", near(e1[2], e0[2] + 120) and near(e1[1], e0[1]))
    wall(e1[0] + 100, e1[1], 0, -90); e2 = edges(); check("pared horizontal", near(e2[3], e1[3] + 90) and near(e2[2], e1[2])); shot("w_movidas")
    wall(e2[0], 200, -3000, 0); vw = rect(view())[2]; check("tope: la escena conserva 300", near(edges()[0], 300))
    e = edges(); wall(e[0] + 100, e[1], 0, 3000); shot("w_tope"); check("tope: el explorador conserva 240", near(edges()[3], 240))
    def twice(x, y):
        h = view(); k = u.GetDpiForWindow(h) / 96; u.SendMessageW(h, 0x203, 1, int(y * k) << 16 | int(x * k)); time.sleep(0.4)
    e = edges(); twice(e[0] + 100, e[1]); twice(edges()[0], 200); e = edges(); check("doble clic las devuelve a su sitio", all(near(a, b) for a, b in zip(e, e0)))
    first = title()
    click(br, 150, 48 + 40 + 32 + 76 * 2 + 30); time.sleep(1.2)   # la fila de debajo del modelo abierto
    check("clic cambia el modelo sin abrir otra pestana", title() != first and n_tabs() == 1); shot("b2_otro_modelo")
    k = u.GetDpiForWindow(br) / 96; l = int((48 + 40 + 32 + 76 * 3 + 30) * k) << 16 | int(150 * k)
    u.SendMessageW(br, 0x201, 1 | 8, l); u.SendMessageW(br, 0x202, 8, l); time.sleep(1.2)
    check("Ctrl+clic abre pestana nueva", n_tabs() == 2)
    btn(2); up = addr(); check("subir", up.lower() == models.rsplit("\\", 1)[0].lower()); shot("b3_subir")
    btn(0); check("atras", addr().lower() == models.lower())
    btn(1); check("adelante", addr() == up)
    nav("C:\\no existe esta carpeta"); shot("b4_error"); btn(0); check("ruta inexistente no rompe la navegacion", addr().lower() == models.lower())
    nav("danados"); check("ruta relativa escrita", addr().lower() == (models + "\\danados").lower()); time.sleep(3); shot("b5_danados")
    nav('"' + F("stl_texto.stl") + '"'); time.sleep(1); check("direccion de un modelo lo abre", title().startswith("stl_texto.stl") and addr().lower() == models.lower())
    nav("C:"); check("raiz", addr() == "C:\\"); btn(2); check("subir desde la raiz: equipo", addr() == "Este equipo"); shot("b6_equipo")
    btn(0); btn(0); time.sleep(.5)
    u.SetWindowPos(C.c_void_p(top), None, 0, 0, 900, 700, 0x16); shot("b7_estrecha")
    u.SendMessageW(view(), 0x100, ord("E"), 0); check("E lo oculta", not u.IsWindowVisible(br)); shot("b8_oculto")
    u.SendMessageW(view(), 0x100, ord("E"), 0); check("E lo muestra", u.IsWindowVisible(br))
    u.PostMessageW(top, 0x10, 0, 0); check("cierre limpio", p.wait(5) == 0); print("fallos:", global_ok.count(False))
finally:
    if p.poll() is None: print("no termino solo"); p.kill()
