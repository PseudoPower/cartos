#!/usr/bin/env python3
"""Turns a BDF bitmap font into an LVGL font in C that is read straight from flash.

    pixel_font.py FONT.bdf NAME > NAME.c

Takes ASCII, Latin-1, Latin Extended-A and the characters of GB 2312. Needs
nothing but the standard library. Same input, same output."""
import sys


def wanted():
    chars = set(range(0x20, 0x7F)) | set(range(0xA0, 0x180)) | {0x2013, 0x2014, 0x2022, 0x2026, 0x20AC, 0xFFFD}
    for hi in range(0xA1, 0xF8):
        for lo in range(0xA1, 0xFF):
            try:
                chars.add(ord(bytes((hi, lo)).decode("gb2312")))
            except UnicodeDecodeError:
                pass
    return chars


def read(path):
    """Font properties, and per code point: advance, w, h, x, y, rows as integers."""
    props, glyphs, g, rows = {}, {}, {}, None
    with open(path, encoding="utf-8") as f:
        for line in f:
            key, _, rest = line.rstrip("\n").partition(" ")
            if key == "ENDCHAR":
                w, h, x, y = g["BBX"]
                shift = (8 - w % 8) % 8
                glyphs[g["ENCODING"][0]] = (g["DWIDTH"][0], w, h, x, y, [int(r, 16) >> shift for r in rows])
                rows = None
            elif rows is not None:
                rows.append(key)
            elif key == "BITMAP":
                rows = []
            elif key in ("ENCODING", "DWIDTH", "BBX"):
                g[key] = [int(v) for v in rest.split()]
            elif key in ("FONT_ASCENT", "FONT_DESCENT"):
                props[key] = int(rest)
    return props, glyphs


def trimmed(glyph):
    """Without empty rows and columns around the ink."""
    adv, w, h, x, y, rows = glyph
    while rows and rows[-1] == 0:
        rows, h, y = rows[:-1], h - 1, y + 1
    while rows and rows[0] == 0:
        rows, h = rows[1:], h - 1
    if not rows:
        return adv, 0, 0, 0, 0, []
    while all(r >> (w - 1) & 1 == 0 for r in rows):
        w, x = w - 1, x + 1
    while all(r & 1 == 0 for r in rows):
        rows, w = [r >> 1 for r in rows], w - 1
    return adv, w, h, x, y, rows


def table(values, per_line):
    for i in range(0, len(values), per_line):
        yield "    " + ",".join(values[i:i + per_line]) + ","


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    props, glyphs = read(sys.argv[1])
    name = sys.argv[2]
    chars = sorted(c for c in wanted() if c in glyphs)
    bitmap, dsc, seen = bytearray(), ["{0}"], {}
    for c in chars:
        adv, w, h, x, y, rows = trimmed(glyphs[c])
        bits = "".join(format(r, f"0{w}b") for r in rows)
        bits += "0" * (-len(bits) % 8)
        data = bytes(int(bits[i:i + 8], 2) for i in range(0, len(bits), 8))
        at = seen.setdefault(data, len(bitmap))
        if at == len(bitmap):
            bitmap += data
        dsc.append(f"{{{at},{adv * 16},{w},{h},{x},{y}}}")
    size = len(bitmap) + 8 * len(dsc) + 2 * len(chars)
    out = [
        f"/* Made by tools/pixel_font.py, do not edit: {len(chars)} characters, {size} bytes. */",
        '#include "cart_pixel_font.h"', "",
        "static const uint8_t bitmap[] = {", *table([str(b) for b in bitmap], 32), "};", "",
        "static const lv_font_fmt_txt_glyph_dsc_t glyphs[] = {", *table(dsc, 6), "};", "",
        "static const uint16_t chars[] = {", *table([str(c - 0x20) for c in chars], 20), "};", "",
        "static const lv_font_fmt_txt_cmap_t cmap = {",
        f"    .range_start = 32, .range_length = {chars[-1] - 0x20 + 1}, .glyph_id_start = 1, .unicode_list = chars,",
        f"    .list_length = {len(chars)}, .type = LV_FONT_FMT_TXT_CMAP_SPARSE_TINY", "};", "",
        "static const lv_font_fmt_txt_dsc_t dsc = {",
        "    .glyph_bitmap = bitmap, .glyph_dsc = glyphs, .cmaps = &cmap, .cmap_num = 1, .bpp = 1", "};", "",
        f"const lv_font_t {name} = {{",
        "    .get_glyph_dsc = lv_font_get_glyph_dsc_fmt_txt, .get_glyph_bitmap = lv_font_get_bitmap_fmt_txt,",
        f"    .line_height = {props['FONT_ASCENT'] + props['FONT_DESCENT']}, .base_line = {props['FONT_DESCENT']}, .dsc = &dsc",
        "};",
    ]
    print("\n".join(out))


if __name__ == "__main__":
    main()
