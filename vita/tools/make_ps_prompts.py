#!/usr/bin/env python3
"""Builds res/pc/textures/frontend/controller_sheet_ps.png for the PlayStation
prompt style (Vita build).

Starts from ReChan's own controller_sheet_default.png (same 632x1808 layout,
so prompticons.h's grids apply unchanged) and redraws only the cells the game
reads: face buttons (row 0), Start/Back (menu row). The glyphs are plain
geometric symbols drawn here (triangle, circle, cross, square, text pills);
no third-party artwork. The D-pad and unused cells stay as they are.

Run from the repo root:  python3 vita/tools/make_ps_prompts.py
"""
from PIL import Image, ImageDraw, ImageFont

SRC = "res/pc/textures/frontend/controller_sheet_default.png"
DST = "res/pc/textures/frontend/controller_sheet_ps.png"
FONT = "res/pc/fonts/Roboto-Regular.ttf"
SS = 4                      # supersampling for anti-aliased edges
CELL = 96
BG = (42, 42, 42, 255)      # same disc colour as the default sheet
# Face grid: origin (16,16), step 168. Column order is the GpBtn slot the
# game asks for: Y, B, A, X  ->  Triangle, Circle, Cross, Square on a Vita.
FACE = [(16 + 168 * i, 16) for i in range(4)]
FACE_ROW1 = [(16 + 168 * i, 16 + 168) for i in range(4)]   # uncoloured variant
MENU = [(16, 1696), (16 + 154, 1696)]                      # Start, Back(Select)
COLOURS = {
    "triangle": (64, 226, 160, 255),
    "circle": (255, 102, 102, 255),
    "cross": (124, 178, 232, 255),
    "square": (255, 105, 180, 255),
}
WHITE = (255, 255, 255, 255)


def disc():
    n = CELL * SS
    im = Image.new("RGBA", (n, n), (0, 0, 0, 0))
    ImageDraw.Draw(im).ellipse((2 * SS, 2 * SS, n - 2 * SS, n - 2 * SS), fill=BG)
    return im


def symbol(kind, colour):
    im = disc()
    d = ImageDraw.Draw(im)
    n = CELL * SS
    c = n / 2
    w = int(7 * SS)                       # stroke width
    r = n * 0.24                          # symbol half-size
    if kind == "triangle":
        pts = [(c, c - r * 1.05), (c + r * 1.1, c + r * 0.78), (c - r * 1.1, c + r * 0.78)]
        d.line(pts + [pts[0]], fill=colour, width=w, joint="curve")
    elif kind == "circle":
        d.ellipse((c - r, c - r, c + r, c + r), outline=colour, width=w)
    elif kind == "cross":
        d.line((c - r, c - r, c + r, c + r), fill=colour, width=w)
        d.line((c - r, c + r, c + r, c - r), fill=colour, width=w)
    elif kind == "square":
        q = r * 0.92
        d.rectangle((c - q, c - q, c + q, c + q), outline=colour, width=w)
    return im.resize((CELL, CELL), Image.LANCZOS)


def pill(text):
    n = CELL * SS
    im = Image.new("RGBA", (n, n), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    h = n * 0.46
    d.rounded_rectangle((2 * SS, c0 := n / 2 - h / 2, n - 2 * SS, c0 + h), radius=h / 2, fill=BG)
    font = ImageFont.truetype(FONT, int(19 * SS))
    tw = d.textlength(text, font=font)
    d.text(((n - tw) / 2, n / 2), text, font=font, fill=WHITE, anchor="lm")
    return im.resize((CELL, CELL), Image.LANCZOS)


def put(sheet, img, xy):
    x, y = xy
    sheet.paste((0, 0, 0, 0), (x, y, x + CELL, y + CELL))
    sheet.alpha_composite(img, (x, y))


def main():
    sheet = Image.open(SRC).convert("RGBA")
    kinds = ["triangle", "circle", "cross", "square"]
    for kind, xy in zip(kinds, FACE):
        put(sheet, symbol(kind, COLOURS[kind]), xy)
    for kind, xy in zip(kinds, FACE_ROW1):
        put(sheet, symbol(kind, WHITE), xy)
    # The default sheet's menu glyphs are wider than one cell; clear the row.
    sheet.paste((0, 0, 0, 0), (0, MENU[0][1] - 8, sheet.width, sheet.height))
    put(sheet, pill("START"), MENU[0])
    put(sheet, pill("SELECT"), MENU[1])
    sheet.save(DST, optimize=True)
    print("wrote", DST, sheet.size)


if __name__ == "__main__":
    main()
