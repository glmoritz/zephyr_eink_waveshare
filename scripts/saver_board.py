#!/usr/bin/env python3
"""Generate the screensaver's chessboard (CONFIG_LLSS_SAVER_BOARD).

    scripts/saver_board.py            write the files
    scripts/saver_board.py --check    exit 1 if they are out of date

The board is the one the two-colour shell is printed with (case/README.md, "The
chessboard shell"): both come from case/tools/chess_pattern.py, so the squares run on
from the plastic to the glass. Dark squares are solid at the glass's edge and turn
into hatching towards the clock, as in old printed chess diagrams, in pure black and
white. Output:

    src/saver_board.bin       I1 palette (8 bytes) + 800x480 packed bitmap, 1 = white
    src/dseg_halo_160.c       the clock's digits grown by HALO_CLOCK px
    src/chicago_halo_18.c     the text font grown by HALO_TEXT px
    src/material_halo_40.c    the icon font grown by HALO_TEXT px

The firmware draws each text twice: the halo font in white, then the font itself in
black. A panel that sits off-centre in the window is trimmed with TRIM_PX.
"""
import math
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "case", "tools"))
import chess_pattern as cp  # noqa: E402

W, H, PIXEL = 800, 480, 0.108        # px, px, mm
WINDOW_X, WINDOW_Y = 3.0, -4.1       # model position of pixel (0, 0)'s outer corner
TRIM_PX = (0, 0)                     # the board's shift on the glass, right and down

# The clock's box (four digits and a colon, 160 px font, centred), plus the text lines
CLOCK = (132, 132, 669, 347)         # x0, y0, x1, y1
LINES = 14                           # hatching lines per square, along its diagonal
INK_MIN = 0.20                       # share of black in the hatching next to the clock
INK_MAX = 1.02                       # > 1: lines merge before the solid edge
SWELL = 1.3                          # how late the lines grow
SOLID_PX = 20                        # solid black along the glass's edge

HALO_CLOCK, HALO_TEXT = 7, 6         # px


def board():
    out = bytearray(b"\x00\x00\x00\xff\xff\xff\xff\xff")       # 0 = black, 1 = white (BGRA)
    x0, y0, x1, y1 = CLOCK
    for j in range(H):
        py = j + 0.5
        bits = 0
        for i in range(W):
            px = i + 0.5
            u, v = cp.front(WINDOW_X + (px - TRIM_PX[0]) * PIXEL, WINDOW_Y - (py - TRIM_PX[1]) * PIXEL)
            black = cp.is_dark(math.floor(u + 0.5), math.floor(v + 0.5))
            if black:
                inner = math.hypot(max(x0 - px, px - x1, 0), max(y0 - py, py - y1, 0))
                outer = max(min(px, W - px, py, H - py) - SOLID_PX, 0)
                t = inner / (inner + outer) if inner > 0 else 0.0
                ink = INK_MIN + (INK_MAX - INK_MIN) * t ** SWELL
                black = abs(((u - v) * LINES) % 1.0 - 0.5) * 2 <= ink
            bits = bits << 1 | (not black)
        out += bits.to_bytes(W // 8, "big")
    return bytes(out)


def halo_font(source, font, name, radius, space_as=None):
    """An LVGL 1 bpp plain font (C text) with every glyph grown by a disc.

    space_as: a letter. The space becomes a solid block of that letter's height, so no
    hatching shows between words, where it would read as dots and commas.
    """
    text = open(os.path.join(ROOT, source)).read()
    assert re.search(r"\.bpp = 1,", text) and re.search(r"\.bitmap_format = 0,", text), source
    body = re.search(r"glyph_bitmap\[\] = \{(.*?)\};", text, re.S).group(1)
    data = [int(x, 16) for x in re.findall(r"0x[0-9a-fA-F]+", re.sub(r"/\*.*?\*/", "", body, flags=re.S))]
    glyphs = [tuple(map(int, g)) for g in re.findall(
        r"\.bitmap_index = (\d+), \.adv_w = (\d+), \.box_w = (\d+), \.box_h = (\d+),"
        r" \.ofs_x = (-?\d+), \.ofs_y = (-?\d+)", text)]
    cmaps = re.search(r"(static const uint16_t unicode_list_0.*?)?/\*Collect the unicode lists.*?\n\};\n", text, re.S).group(0)
    line_height = int(re.search(r"\.line_height = (\d+)", text).group(1))
    base_line = int(re.search(r"\.base_line = (-?\d+)", text).group(1))
    reach = [(dy, math.isqrt(radius * radius - dy * dy)) for dy in range(-radius, radius + 1)]

    out, dsc = [], []
    for gid, (index, adv, w, h, ox, oy) in enumerate(glyphs):
        rows = []
        for r in range(h):
            row = 0
            for c in range(w):
                bit = r * w + c
                row = row << 1 | (data[index + (bit >> 3)] >> (7 - (bit & 7)) & 1)
            rows.append(row)
        if space_as and gid == 1:              # U+0020: the ASCII range starts at glyph 1
            w, h, ox, oy = (adv + 15) // 16, glyphs[1 + ord(space_as) - 32][3], 0, 0
            rows = [(1 << w) - 1] * h
        if not any(rows):
            dsc.append((len(out), adv, min(w, 1), min(h, 1), 0, 0))
            out += [0] * min(w * h, 1)
            continue
        gw, gh = w + 2 * radius, h + 2 * radius
        grown = [0] * gh
        for r, row in enumerate(rows):
            for dy, dx in reach:
                wide = 0
                for s in range(-dx, dx + 1):
                    wide |= row << (radius + s)
                grown[r + radius + dy] |= wide
        bits = 0
        for row in grown:
            bits = bits << gw | row
        size = (gw * gh + 7) // 8
        dsc.append((len(out), adv, gw, gh, ox - radius, oy - radius))
        out += (bits << (size * 8 - gw * gh)).to_bytes(size, "big")

    c = ["/* Generated by scripts/saver_board.py: %s grown by %d px. Do not edit. */" % (font, radius),
         '#include "lvgl.h"', "",
         "static LV_ATTRIBUTE_LARGE_CONST const uint8_t glyph_bitmap[] = {"]
    c += ["    " + " ".join("0x%02x," % b for b in out[k:k + 16]) for k in range(0, len(out), 16)]
    c += ["};", "", "static const lv_font_fmt_txt_glyph_dsc_t glyph_dsc[] = {"]
    c += ["    {.bitmap_index = %d, .adv_w = %d, .box_w = %d, .box_h = %d, .ofs_x = %d, .ofs_y = %d}," % g for g in dsc]
    c += ["};", "", cmaps.rstrip(), "",
          "static const lv_font_fmt_txt_dsc_t font_dsc = {",
          "    .glyph_bitmap = glyph_bitmap,", "    .glyph_dsc = glyph_dsc,", "    .cmaps = cmaps,",
          "    .kern_dsc = NULL,", "    .kern_scale = 0,",
          "    .cmap_num = %d," % cmaps.count(".range_start"), "    .bpp = 1,", "    .kern_classes = 0,",
          "    .bitmap_format = 0,", "};", "",
          "const lv_font_t %s = {" % name,
          "    .get_glyph_dsc = lv_font_get_glyph_dsc_fmt_txt,",
          "    .get_glyph_bitmap = lv_font_get_bitmap_fmt_txt,",
          "    .line_height = %d, /* the font's, plus the halo above and below */" % (line_height + 2 * radius),
          "    .base_line = %d," % (base_line + radius),
          "    .subpx = LV_FONT_SUBPX_NONE,", "    .static_bitmap = 0,", "    .dsc = &font_dsc,",
          "    .fallback = NULL,", "    .user_data = NULL,", "};", ""]
    return "\n".join(c).encode()


def main():
    files = {
        "src/saver_board.bin": board(),
        "src/dseg_halo_160.c": halo_font("src/dseg_bold_italic_160.c", "dseg_bold_italic_160",
                                         "dseg_halo_160", HALO_CLOCK),
        "src/chicago_halo_18.c": halo_font("src/chicago_18.c", "chicago_18", "chicago_halo_18", HALO_TEXT,
                                           space_as="H"),
        "src/material_halo_40.c": halo_font("src/material_design_40.c", "material_design_40",
                                            "material_halo_40", HALO_TEXT),
    }
    stale = 0
    for name, data in files.items():
        path = os.path.join(ROOT, name)
        same = os.path.exists(path) and open(path, "rb").read() == data
        stale += not same
        if not same and "--check" not in sys.argv[1:]:
            with open(path, "wb") as f:
                f.write(data)
        print("%-24s %7d bytes  %s" % (name, len(data), "unchanged" if same else "CHANGED"))
    return 1 if stale and "--check" in sys.argv[1:] else 0


if __name__ == "__main__":
    sys.exit(main())
