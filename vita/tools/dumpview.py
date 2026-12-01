#!/usr/bin/env python3
"""Convert a ReChanVita debug dump (L+R+Select on the console) to PNGs.

Inputs (from ux0:data/rechan/): vram_dump.bin, .atlas, .entries.txt, .screen
Outputs into OUTDIR: screen.png, atlas.png, atlas_alpha.png (key flags),
vram_raw.png (16-bit words as 5:5:5 colour) and entries.png (atlas with the
entry rectangles outlined).
"""
import struct, sys, os
from PIL import Image, ImageDraw

def main(dump, outdir):
    os.makedirs(outdir, exist_ok=True)
    if os.path.exists(dump + ".screen"):
        d = open(dump + ".screen", "rb").read()
        w, h = struct.unpack("<ii", d[:8])
        Image.frombytes("RGB", (w, h), d[8:8 + w * h * 3]).save(os.path.join(outdir, "screen.png"))
    if os.path.exists(dump):
        d = open(dump, "rb").read()
        w, h = struct.unpack("<ii", d[:8])
        words = struct.unpack("<%dH" % (w * h), d[8:8 + w * h * 2])
        img = Image.new("RGB", (w, h))
        px = [((c & 31) * 255 // 31, ((c >> 5) & 31) * 255 // 31, ((c >> 10) & 31) * 255 // 31) for c in words]
        img.putdata(px)
        img.save(os.path.join(outdir, "vram_raw.png"))
    if os.path.exists(dump + ".atlas"):
        d = open(dump + ".atlas", "rb").read()
        atlas = Image.frombytes("RGBA", (1024, 1024), d[:1024 * 1024 * 4])
        atlas.convert("RGB").save(os.path.join(outdir, "atlas.png"))
        atlas.getchannel("A").save(os.path.join(outdir, "atlas_alpha.png"))
        if os.path.exists(dump + ".entries.txt"):
            boxed = atlas.convert("RGB")
            dr = ImageDraw.Draw(boxed)
            for line in open(dump + ".entries.txt"):
                if line.startswith("#") or not line.strip():
                    continue
                tp, cba, x0, y0, x1, y1, ax, ay = map(int, line.split())
                dr.rectangle([ax, ay, ax + x1 - x0, ay + y1 - y0], outline=(0, 255, 0))
            boxed.save(os.path.join(outdir, "entries.png"))

if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2])
