"""Une varios PNG en una lamina con nombres, para revisar los dibujos de un vistazo (necesita Pillow)."""
import sys
from pathlib import Path
from PIL import Image, ImageDraw
out, cols, files = sys.argv[1], int(sys.argv[2]), sys.argv[3:]
ims = [Image.open(f).convert("RGBA") for f in files]
w = max(i.width for i in ims) + 8; h = max(i.height for i in ims) + 22
s = Image.new("RGBA", (w * cols, h * -(-len(ims) // cols)), (246, 247, 249, 255))
d = ImageDraw.Draw(s)
for k, (i, f) in enumerate(zip(ims, files)):
    x, y = k % cols * w, k // cols * h
    s.alpha_composite(i, (x + 4, y + 2)); d.text((x + 6, y + h - 16), Path(f).stem[:36], fill=(30, 30, 30))
s.convert("RGB").save(out)
