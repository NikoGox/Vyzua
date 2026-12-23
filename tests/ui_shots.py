"""Abre el visor compilado, le manda clics y teclas por mensajes y guarda capturas. Uso: ui_shots.py <exe> <carpeta_modelos> <salida>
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
p = subprocess.Popen([exe]) if len(sys.argv) > 4 else subprocess.Popen([exe, F("obj_simple.obj"), F("stl_binario.stl"), F("fbx_texto.fbx")])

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
    if len(sys.argv) > 4:  # solo la pagina de inicio
        shot("0_inicio"); u.PostMessageW(top, 0x10, 0, 0); print("inicio, cierre:", p.wait(5)); sys.exit()
    time.sleep(0.5)
    s = next(windows(None, "VyzuaSplash"), None); print("logo de arranque:", bool(s))
    if s: shot("0_logo", s)
    time.sleep(1.8); print("logo retirado:", next(windows(None, "VyzuaSplash"), None) is None)
    shot("1_pestanas")
    v = view(); u.SendMessageW(v, 0x100, ord("4"), 0); shot("2_estudio")
    w, h = size(v); cx = (w - 290) / 2
    click(v, cx + 9.5 * 28 - 140, h - 14 - 80 + 58)            # abre el selector
    shot("3_selector")
    click(v, cx + 110 - 40, h - 14 - 80 - 172 + 60)            # tono dentro del cuadro
    click(v, cx, h - 14 - 80 + 22)                             # material central
    shot("4_metal")
    bar = next(windows(top, "VyzuaTabs"))
    click(bar, 6 + 220 * 2 + 60, 20); u.SendMessageW(view(), 0x100, ord("4"), 0); time.sleep(0.4)
    click(view(), cx + 90, h - 14 - 80 + 22); shot("5_tercera_transparente")
    # segunda copia: debe entregar su archivo y terminar
    q = subprocess.run([exe, F("ply_texto.ply"), F("obj_simple.obj")], timeout=8)
    n = sum(1 for _ in windows(top, "VyzuaViewer")); shot("6_segunda_copia")
    print("segunda copia salio con", q.returncode, "- visores creados:", n)
    u.PostMessageW(top, 0x10, 0, 0); print("cierre normal:", p.wait(5))
finally:
    if p.poll() is None: print("no termino solo"); p.kill()
