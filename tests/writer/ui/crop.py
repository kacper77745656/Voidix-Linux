#!/usr/bin/python3 -I
"""crop.py IN.ppm OUT.png [x y w h [zoom]]: a part of a screenshot as PNG (for looking at it)."""
import sys
from PIL import Image
im = Image.open(sys.argv[1])
if len(sys.argv) > 3:
    x, y, w, h = map(int, sys.argv[3:7])
    im = im.crop((x, y, x + w, y + h))
    z = float(sys.argv[7]) if len(sys.argv) > 7 else 1
    if z != 1:
        im = im.resize((int(im.width * z), int(im.height * z)), Image.LANCZOS)
im.save(sys.argv[2])
