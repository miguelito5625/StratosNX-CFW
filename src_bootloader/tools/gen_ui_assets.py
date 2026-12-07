#!/usr/bin/env python3
"""
Generate 1280x720 32-bit BGRX BMP assets for StratosNX-CFW Bootloader
directly from the reference design artwork.
"""
import os
import struct
import numpy as np
from PIL import Image, ImageDraw, ImageFilter, ImageEnhance

SRC_IMG = r"C:\Users\exbinario\.gemini\antigravity\brain\f6f0d184-d8c0-4c40-a3b8-cfb428bdf8f5\.user_uploaded\media_1796612237456_a12b5990.jpg"
OUT_DIR = r"c:\Users\exbinario\Documents\desarrollo\antigravity\StratosNX-CFW\SD_card_root\StratosNX\ui"
SCRATCH_DIR = r"C:\Users\exbinario\.gemini\antigravity\brain\f6f0d184-d8c0-4c40-a3b8-cfb428bdf8f5\scratch"

# Pill crop region (matches C constants in ui.h)
PILL_X = 512
PILL_Y = 138
PILL_W = 276
PILL_H = 88

# Battery interior region (preserves outer white/green frame completely)
BATT_IN_X0, BATT_IN_Y0 = 1205, 11
BATT_IN_X1, BATT_IN_Y1 = 1261, 36


def save_bmp32(img_rgb: Image.Image, path: str) -> None:
    """Save a standard bottom-up 32-bit uncompressed BGRX BMP (native X8R8G8B8 for Tegra VIC)."""
    w, h = img_rgb.size
    arr = np.array(img_rgb.convert("RGB"), dtype=np.uint8)
    # Flip vertically for standard bottom-up BMP
    arr = arr[::-1, :, :]
    bgrx = np.empty((h, w, 4), dtype=np.uint8)
    bgrx[:, :, 0] = arr[:, :, 2]  # B
    bgrx[:, :, 1] = arr[:, :, 1]  # G
    bgrx[:, :, 2] = arr[:, :, 0]  # R
    bgrx[:, :, 3] = 0xFF          # X/A
    pixel_bytes = bgrx.tobytes()

    file_size = 14 + 40 + len(pixel_bytes)
    header = struct.pack(
        "<2sIHHI"     # BITMAPFILEHEADER (14 bytes)
        "IiiHHIIiiII",  # BITMAPINFOHEADER (40 bytes)
        b"BM", file_size, 0, 0, 54,
        40, w, h, 1, 32, 0, len(pixel_bytes), 2835, 2835, 0, 0
    )
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as f:
        f.write(header)
        f.write(pixel_bytes)


def make_chamfer_poly(x0, y0, x1, y1, c):
    return [
        (x0 + c, y0), (x1 - c, y0),
        (x1, y0 + c), (x1, y1 - c),
        (x1 - c, y1), (x0 + c, y1),
        (x0, y1 - c), (x0, y0 + c),
    ]


def draw_neon_letter(draw, ch, x, y, w, h, stroke, color):
    """Crisp geometric cyberpunk stroke font matching the 'ON' / 'OFW' lettering."""
    t = stroke
    if ch == "O":
        draw.rounded_rectangle([x, y, x + w, y + h], radius=3, outline=color, width=t)
    elif ch == "F":
        draw.rectangle([x, y, x + t - 1, y + h], fill=color)
        draw.rectangle([x, y, x + w, y + t - 1], fill=color)
        draw.rectangle([x, y + h // 2 - t // 2, x + int(w * 0.85), y + h // 2 + (t - 1) // 2], fill=color)
    elif ch == "N":
        draw.rectangle([x, y, x + t - 1, y + h], fill=color)
        draw.rectangle([x + w - t + 1, y, x + w, y + h], fill=color)
        draw.line([(x + t // 2, y + t // 2), (x + w - t // 2, y + h - t // 2)], fill=color, width=t)
    elif ch == "/":
        draw.line([(x + 1, y + h), (x + w - 1, y)], fill=color, width=t)
    elif ch == "A":
        draw.rectangle([x, y + 3, x + t - 1, y + h], fill=color)
        draw.rectangle([x + w - t + 1, y + 3, x + w, y + h], fill=color)
        draw.rectangle([x + 2, y, x + w - 2, y + t - 1], fill=color)
        draw.rectangle([x, y + h // 2, x + w, y + h // 2 + t - 1], fill=color)


def synthesize_pill_variant(pill_on_rgb: Image.Image, label: str,
                            fill_top, fill_bot, border_col, glow_col, text_col) -> Image.Image:
    """
    Create a matching OFF / N/A emuMMC pill from the exact ON pill:
    - Keeps outer chamfered pill border & 'emuMMC' text on the left 100% identical.
    - Neutralizes the green neon bleed on the right half back to the dark pill interior.
    - Draws a matching chamfered glowing badge on the right with crisp neon text.
    """
    w, h = pill_on_rgb.size
    base = np.array(pill_on_rgb, dtype=np.float32)

    # Desaturate & darken green glow on the right half (x >= 134 inside the pill crop)
    # while carefully preserving the outer slate-blue border at the top/bottom/right edge.
    yy, xx = np.mgrid[0:h, 0:w]
    # Inner dark pill box spans roughly x=12..256, y=12..74 inside the 276x88 crop
    # Green glow is centered around x=140..256, y=10..78
    # Extract clean dark interior color from x=24..34, y=22..66
    dark_ref = np.median(base[22:66, 24:34], axis=(0, 1))  # dark navy/black

    out = base.copy()
    # Build a smooth chamfered interior mask that sits strictly inside the outer pill border
    # Outer pill frame inner wall is roughly (18, 15) to (250, 72) with 14px chamfer
    pill_inner = Image.new("L", (w, h), 0)
    ImageDraw.Draw(pill_inner).polygon(make_chamfer_poly(138, 16, 250, 70, 12), fill=255)
    # Feather only on the left boundary so it blends smoothly beside "emuMMC"
    pill_inner_arr = np.array(pill_inner.filter(ImageFilter.GaussianBlur(radius=2.5)), dtype=np.float32) / 255.0

    # Replace green cast across the whole right half (including outer border glow)
    mask_right = (xx >= 126) & (xx <= 268) & (yy >= 4) & (yy <= 84)
    green_excess = np.clip(out[:, :, 1] - np.maximum(out[:, :, 0], out[:, :, 2]), 0, 255)
    out[:, :, 1] = np.where(mask_right, out[:, :, 1] - green_excess * 0.96, out[:, :, 1])

    # Blend chamfered interior cleanly to dark_ref without touching outer chamfer border
    for c in range(3):
        out[:, :, c] = out[:, :, c] * (1.0 - pill_inner_arr) + dark_ref[c] * pill_inner_arr

    res = Image.fromarray(np.clip(out, 0, 255).astype(np.uint8), "RGB").convert("RGBA")

    # Badge geometry (matches the green ON badge position: x=145..244, y=20..66)
    bx0, by0, bx1, by1 = 145, 20, 244, 66
    poly = make_chamfer_poly(bx0, by0, bx1, by1, 10)

    # 1. Outer soft neon glow layer
    glow_layer = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    gd = ImageDraw.Draw(glow_layer)
    gd.polygon(poly, fill=(glow_col[0], glow_col[1], glow_col[2], 70),
               outline=(glow_col[0], glow_col[1], glow_col[2], 210))
    # Thicker glow stroke
    for inset in (-2, -1, 0, 1):
        p2 = make_chamfer_poly(bx0 + inset, by0 + inset, bx1 - inset, by1 - inset, max(6, 10 - inset))
        gd.polygon(p2, outline=(glow_col[0], glow_col[1], glow_col[2], 150))
    glow_layer = glow_layer.filter(ImageFilter.GaussianBlur(radius=6.5))
    res = Image.alpha_composite(res, glow_layer)

    # 2. Gradient fill inside badge
    fill_layer = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    mask_poly = Image.new("L", (w, h), 0)
    ImageDraw.Draw(mask_poly).polygon(poly, fill=255)
    grad = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    gpx = grad.load()
    for y in range(by0, by1 + 1):
        t = (y - by0) / max(1, (by1 - by0))
        r = int(fill_top[0] * (1 - t) + fill_bot[0] * t)
        g = int(fill_top[1] * (1 - t) + fill_bot[1] * t)
        b = int(fill_top[2] * (1 - t) + fill_bot[2] * t)
        for x in range(bx0, bx1 + 1):
            gpx[x, y] = (r, g, b, 235)
    fill_layer.paste(grad, (0, 0), mask_poly)
    res = Image.alpha_composite(res, fill_layer)

    # 3. Crisp neon border (2px) + subtle inner highlight
    bd_layer = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    bd = ImageDraw.Draw(bd_layer)
    bd.polygon(poly, outline=(border_col[0], border_col[1], border_col[2], 255))
    bd.polygon(make_chamfer_poly(bx0 + 1, by0 + 1, bx1 - 1, by1 - 1, 9),
               outline=(border_col[0], border_col[1], border_col[2], 230))
    bd.polygon(make_chamfer_poly(bx0 + 2, by0 + 2, bx1 - 2, by1 - 2, 8),
               outline=(255, 255, 255, 70))
    res = Image.alpha_composite(res, bd_layer)

    # 4. Crisp glowing neon label centered inside badge
    txt_glow = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    tg = ImageDraw.Draw(txt_glow)
    txt_sharp = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    ts = ImageDraw.Draw(txt_sharp)

    chars = list(label)
    cw, ch_h, gap = 16, 18, 6
    total_w = len(chars) * cw + (len(chars) - 1) * gap
    tx = (bx0 + bx1 - total_w) // 2
    ty = (by0 + by1 - ch_h) // 2
    for i, ch in enumerate(chars):
        cx = tx + i * (cw + gap)
        draw_neon_letter(tg, ch, cx, ty, cw, ch_h, 4, (glow_col[0], glow_col[1], glow_col[2], 220))
        draw_neon_letter(ts, ch, cx, ty, cw, ch_h, 3, (text_col[0], text_col[1], text_col[2], 255))

    txt_glow = txt_glow.filter(ImageFilter.GaussianBlur(radius=3.0))
    res = Image.alpha_composite(res, txt_glow)
    res = Image.alpha_composite(res, txt_sharp)
    return res.convert("RGB")


def main():
    im = Image.open(SRC_IMG).convert("RGB")
    im = im.resize((1280, 720), Image.Resampling.LANCZOS)
    im = im.filter(ImageFilter.UnsharpMask(radius=1.0, percent=45, threshold=3))

    # 1. Crop emuMMC ON pill BEFORE modifying anything
    pill_on = im.crop((PILL_X, PILL_Y, PILL_X + PILL_W, PILL_Y + PILL_H))
    pill_off = synthesize_pill_variant(
        pill_on, "OFF",
        fill_top=(85, 16, 22),
        fill_bot=(48, 8, 12),
        border_col=(255, 82, 74),
        glow_col=(255, 42, 36),
        text_col=(255, 218, 214),
    )
    pill_na = synthesize_pill_variant(
        pill_on, "N/A",
        fill_top=(46, 54, 68),
        fill_bot=(28, 34, 44),
        border_col=(140, 158, 180),
        glow_col=(100, 118, 140),
        text_col=(200, 212, 226),
    )

    # 2. Clear ONLY battery interior bars in bg.bmp so live battery bars render cleanly
    bg = im.copy()
    bg_draw = ImageDraw.Draw(bg)
    bg_draw.rectangle([BATT_IN_X0, BATT_IN_Y0, BATT_IN_X1 - 1, BATT_IN_Y1 - 1], fill=(6, 14, 13))

    # 3. Save 32-bit BGRX BMPs into SD_card_root/StratosNX/ui/
    save_bmp32(bg, os.path.join(OUT_DIR, "bg.bmp"))
    save_bmp32(pill_on, os.path.join(OUT_DIR, "emummc_on.bmp"))
    save_bmp32(pill_off, os.path.join(OUT_DIR, "emummc_off.bmp"))
    save_bmp32(pill_na, os.path.join(OUT_DIR, "emummc_na.bmp"))

    # 4. Save visual verification previews in scratch/
    os.makedirs(SCRATCH_DIR, exist_ok=True)
    prev_off = bg.copy()
    prev_off.paste(pill_off, (PILL_X, PILL_Y))
    # Draw sample 3-bar battery (75%) and hitbox outlines in preview
    pd = ImageDraw.Draw(prev_off)
    for bi in range(3):
        bx = 1206 + bi * 14
        pd.rectangle([bx, 12, bx + 11, 34], fill=(64, 240, 110))
    # Preview hitboxes
    pd.rectangle([136, 188, 502, 536], outline=(0, 240, 255), width=2)    # ATMOSPHERE
    pd.rectangle([518, 282, 770, 434], outline=(255, 64, 64), width=2)    # OFW
    pd.rectangle([778, 188, 1144, 536], outline=(220, 70, 255), width=2)  # HEKATE
    pd.rectangle([516, 142, 782, 220], outline=(80, 255, 130), width=2)   # emuMMC
    prev_off.save(os.path.join(SCRATCH_DIR, "preview_off_hitboxes.png"))
    pill_off.resize((pill_off.width * 2, pill_off.height * 2), Image.Resampling.NEAREST).save(
        os.path.join(SCRATCH_DIR, "preview_pill_off.png")
    )

    for fn in ["bg.bmp", "emummc_on.bmp", "emummc_off.bmp", "emummc_na.bmp"]:
        p = os.path.join(OUT_DIR, fn)
        print(f"Generated {p} ({os.path.getsize(p):,} bytes)")


if __name__ == "__main__":
    main()
