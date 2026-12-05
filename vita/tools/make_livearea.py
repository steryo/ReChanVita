#!/usr/bin/env python3
"""Turn your own picture into ReChanVita LiveArea images.

ReChanVita ships its own bubble icon and LiveArea art. To use a different picture
on your console (for example a photo of your own game case), run:

    python3 make_livearea.py my_picture.png out_dir
    python3 make_livearea.py my_picture.png out_dir --icon my_icon.png

It writes icon0.png (128x128), bg.png (840x500) and startup.png (280x158) as
8-bit palette PNGs, the format the LiveArea needs. Each image is scaled to cover
its target size and centre-cropped. Copy the results to the console as described
in the README ("Custom bubble and LiveArea").

Requires Pillow (pip install pillow).
"""
import argparse
import os
import sys

from PIL import Image, ImageOps

TARGETS = {
    "icon0.png": (128, 128),
    "bg.png": (840, 500),
    "startup.png": (280, 158),
}


def convert(src: Image.Image, size) -> Image.Image:
    img = ImageOps.fit(src.convert("RGB"), size, method=Image.LANCZOS, centering=(0.5, 0.5))
    return img.quantize(colors=256, method=Image.MEDIANCUT, dither=Image.FLOYDSTEINBERG)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("image", help="picture for the LiveArea background and start button")
    ap.add_argument("out_dir", help="folder to write icon0.png, bg.png and startup.png into")
    ap.add_argument("--icon", help="separate picture for the bubble icon (default: the main picture)")
    args = ap.parse_args()

    main_img = Image.open(args.image)
    icon_img = Image.open(args.icon) if args.icon else main_img
    os.makedirs(args.out_dir, exist_ok=True)

    for name, size in TARGETS.items():
        out = convert(icon_img if name == "icon0.png" else main_img, size)
        path = os.path.join(args.out_dir, name)
        out.save(path, optimize=True)
        print(f"{path}: {size[0]}x{size[1]}, {os.path.getsize(path)} bytes")
    return 0


if __name__ == "__main__":
    sys.exit(main())
