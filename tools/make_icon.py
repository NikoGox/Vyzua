"""Genera res/vyzua.ico y res/logo.png a partir de res/origen (necesita Pillow).
Quita el fondo blanco y, en los tamanos pequenos, acerca el pato para que se reconozca."""
import io, struct
from pathlib import Path
from PIL import Image, ImageChops, ImageDraw, ImageFilter

RES = Path(__file__).resolve().parent.parent / "res"

def cut(name):
    im = Image.open(RES / "origen" / name).convert("RGB")
    r, g, b = im.split()
    white = ImageChops.darker(ImageChops.darker(r, g), b).point(lambda v: 255 if v > 200 else 0)
    for c in ((0, 0), (im.width - 1, 0), (0, im.height - 1), (im.width - 1, im.height - 1)):
        ImageDraw.floodfill(white, c, 128)           # solo el blanco de fuera, no los brillos del pato
    mask = white.point(lambda v: 0 if v == 128 else 255)
    mask = mask.filter(ImageFilter.MinFilter(7)).filter(ImageFilter.GaussianBlur(1))  # sin halo blanco
    im.putalpha(mask)
    im = im.crop(mask.point(lambda v: 255 if v > 127 else 0).getbbox())
    n = max(im.size)
    out = Image.new("RGBA", (n, n))
    out.paste(im, ((n - im.width) // 2, (n - im.height) // 2))
    return out

icon = cut("icono.webp")
n = icon.width
duck = icon.crop([int(n * v) for v in (.17, .13, .85, .87)]) if n else icon
side = max(duck.size)
c = (n * .51, n * .50)
duck = icon.crop([int(c[0] - side / 2), int(c[1] - side / 2), int(c[0] + side / 2), int(c[1] + side / 2)])
round_ = Image.new("L", (duck.width * 2,) * 2)
ImageDraw.Draw(round_).rounded_rectangle((0, 0, duck.width * 2 - 1, duck.width * 2 - 1), duck.width * .4, fill=255)
duck.putalpha(ImageChops.darker(duck.getchannel("A"), round_.resize(duck.size, Image.LANCZOS)))

sizes, data = [16, 20, 24, 32, 40, 48, 64, 96, 128, 256], []
for s in sizes:
    im = (duck if s <= 40 else icon).resize((s, s), Image.LANCZOS)
    if s <= 32:
        im = im.filter(ImageFilter.UnsharpMask(.6, 70, 0))
    f = io.BytesIO(); im.save(f, "PNG", optimize=True); data.append(f.getvalue())
head, off = struct.pack("<HHH", 0, 1, len(sizes)), 6 + 16 * len(sizes)
for s, d in zip(sizes, data):
    head += struct.pack("<BBBBHHII", s % 256, s % 256, 0, 0, 1, 32, len(d), off); off += len(d)
(RES / "vyzua.ico").write_bytes(head + b"".join(data))
cut("logo.webp").resize((640, 640), Image.LANCZOS).save(RES / "logo.png", optimize=True)
