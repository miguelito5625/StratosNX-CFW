#!/usr/bin/env python3
"""
Generate 8-bit anti-aliased UI font pack (SD_card_root/StratosNX/ui/ui_fonts.bin)
for StratosNX-CFW Bootloader cyberpunk modals & emuMMC creation wizard.

Binary layout (little-endian):
  Header (16 bytes):
    u32 magic       = 0x544E4653 ("SFNT")
    u32 version     = 1
    u32 font_count  = 4
    u32 glyph_count = 111 (95 ASCII 32..126 + 16 extended Spanish/UI chars)
  Font table (font_count * 16 bytes):
    u16 line_h
    u16 ascent
    u32 glyph_table_off
    u32 bitmap_base_off
    u32 reserved
  Per-font glyph table (glyph_count * 12 bytes):
    u32 data_off (relative to bitmap_base_off)
    u8  w, h
    s8  xoff, yoff
    u8  xadv
    u8  pad[3]
  Per-font bitmap data:
    raw 8-bit alpha bytes (w * h per glyph)
"""
import os
import struct
from PIL import Image, ImageDraw, ImageFont

OUT_PATH = r"c:\Users\exbinario\Documents\desarrollo\antigravity\StratosNX-CFW\SD_card_root\StratosNX\ui\ui_fonts.bin"

UI_FONT_MAGIC = 0x544E4653  # "SFNT"
UI_FONT_VERSION = 1

# Exact glyph order matching ui.c _utf8_to_glyph_idx()
ASCII_CHARS = [chr(c) for c in range(32, 127)]  # 95 glyphs (indices 0..94)
EXT_CHARS = [
    "\u00e1",  # 95: á
    "\u00e9",  # 96: é
    "\u00ed",  # 97: í
    "\u00f3",  # 98: ó
    "\u00fa",  # 99: ú
    "\u00f1",  # 100: ñ
    "\u00fc",  # 101: ü
    "\u00c1",  # 102: Á
    "\u00c9",  # 103: É
    "\u00cd",  # 104: Í
    "\u00d3",  # 105: Ó
    "\u00da",  # 106: Ú
    "\u00d1",  # 107: Ñ
    "\u00a1",  # 108: ¡
    "\u00bf",  # 109: ¿
    "\u2022",  # 110: •
]
ALL_CHARS = ASCII_CHARS + EXT_CHARS
assert len(ALL_CHARS) == 111

FONTS_DIR = r"C:\Windows\Fonts"

# (name, ttf_filename, size_px, variation_weight, horiz_stretch, extra_tracking, line_h)
FONT_SPECS = [
    # 0: UI_FONT_TITLE - Wide geometric sci-fi bold title ("CREANDO emuMMC")
    ("TITLE", "bahnschrift.ttf", 28, 700, 1.15, 1, 32),
    # 1: UI_FONT_SUB   - Crisp semi-bold UI sans ("Progreso: 62%", buttons)
    ("SUB",   "segoeuib.ttf",    18, None, 1.00, 0, 22),
    # 2: UI_FONT_BODY  - Clean readable UI sans (status lines, subtitles, footer)
    ("BODY",  "segoeui.ttf",     15, None, 1.00, 0, 19),
    # 3: UI_FONT_MONO  - Crisp compact terminal monospace (log console)
    ("MONO",  "consola.ttf",     13, None, 1.00, 0, 16),
]


def load_font(filename: str, size_px: int, variation_weight):
    path = os.path.join(FONTS_DIR, filename)
    f = ImageFont.truetype(path, size_px)
    if variation_weight is not None:
        try:
            # Bahnschrift has weight (wght) and width (wdth) axes
            f.set_variation_by_axes([variation_weight, 100])
        except Exception:
            pass
    return f


def rasterize_font(spec):
    name, ttf_name, size_px, var_weight, h_stretch, extra_track, line_h = spec
    font = load_font(ttf_name, size_px, var_weight)
    ascent, descent = font.getmetrics()

    glyph_entries = []
    bitmap_chunks = bytearray()

    canvas_w = max(64, int(size_px * 3))
    canvas_h = max(64, int(size_px * 2.5))
    ox = 12
    oy = 12

    for ch in ALL_CHARS:
        adv_raw = font.getlength(ch)
        xadv = int(round(adv_raw * h_stretch)) + extra_track
        if xadv < 1:
            xadv = 1
        if xadv > 255:
            xadv = 255

        if ch == " ":
            glyph_entries.append((0, 0, 0, 0, 0, xadv))
            continue

        img = Image.new("L", (canvas_w, canvas_h), 0)
        draw = ImageDraw.Draw(img)
        draw.text((ox, oy), ch, fill=255, font=font)

        if abs(h_stretch - 1.0) > 0.01:
            new_w = int(round(canvas_w * h_stretch))
            img = img.resize((new_w, canvas_h), Image.Resampling.BICUBIC)
            ox_eff = int(round(ox * h_stretch))
        else:
            ox_eff = ox

        bbox = img.getbbox()
        if not bbox:
            glyph_entries.append((0, 0, 0, 0, 0, xadv))
            continue

        bx0, by0, bx1, by1 = bbox
        crop = img.crop((bx0, by0, bx1, by1))
        gw, gh = crop.size

        # Clamp to s8 / u8 safe ranges
        xoff = bx0 - ox_eff
        yoff = by0 - oy
        xoff = max(-128, min(127, xoff))
        yoff = max(-128, min(127, yoff))
        gw = min(255, gw)
        gh = min(255, gh)
        if crop.size != (gw, gh):
            crop = crop.crop((0, 0, gw, gh))

        data_off = len(bitmap_chunks)
        bitmap_chunks.extend(crop.tobytes())
        glyph_entries.append((data_off, gw, gh, xoff, yoff, xadv))

    print(f"  Font {name:5s}: line_h={line_h:2d} ascent={ascent:2d} bitmap={len(bitmap_chunks):6d} bytes")
    return {
        "line_h": line_h,
        "ascent": ascent,
        "glyphs": glyph_entries,
        "bitmaps": bytes(bitmap_chunks),
    }


def main():
    print("Generating StratosNX bootloader anti-aliased font pack...")
    fonts = [rasterize_font(spec) for spec in FONT_SPECS]

    header_sz = 16
    font_table_sz = len(fonts) * 16
    cursor = header_sz + font_table_sz

    font_descs = []
    body = bytearray()

    for f in fonts:
        glyph_table_off = cursor
        glyph_table = bytearray()
        for (data_off, gw, gh, xoff, yoff, xadv) in f["glyphs"]:
            glyph_table.extend(struct.pack("<IBBbbBBBB", data_off, gw, gh, xoff, yoff, xadv, 0, 0, 0))
        bitmap_base_off = glyph_table_off + len(glyph_table)
        bitmaps = f["bitmaps"]
        # 4-byte align next font block
        pad_len = (4 - (len(bitmaps) % 4)) % 4

        font_descs.append(struct.pack(
            "<HHIII",
            f["line_h"],
            f["ascent"],
            glyph_table_off,
            bitmap_base_off,
            len(bitmaps),
        ))
        body.extend(glyph_table)
        body.extend(bitmaps)
        body.extend(b"\x00" * pad_len)
        cursor = bitmap_base_off + len(bitmaps) + pad_len

    header = struct.pack("<IIII", UI_FONT_MAGIC, UI_FONT_VERSION, len(fonts), len(ALL_CHARS))

    os.makedirs(os.path.dirname(OUT_PATH), exist_ok=True)
    with open(OUT_PATH, "wb") as fp:
        fp.write(header)
        for fd in font_descs:
            fp.write(fd)
        fp.write(body)

    total = os.path.getsize(OUT_PATH)
    print(f"Wrote {OUT_PATH} ({total:,} bytes)")


if __name__ == "__main__":
    main()
