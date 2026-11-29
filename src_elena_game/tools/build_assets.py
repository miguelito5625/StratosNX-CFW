#!/usr/bin/env python3
"""
Asset builder for "Elena a Traves del Mundo de Peluche" (Nintendo Switch).
- Extracts & removes backgrounds from the 2 character reference sheets into romfs/sprites/
- Generates icon.jpg (256x256), title_bg.png (1280x720), HUD & tile PNGs
- Synthesizes lightweight 16-bit WAV BGM and SFX in romfs/audio/
- Copies a rounded playful TTF font into romfs/fonts/font.ttf
"""

import math
import os
import shutil
import struct
import wave
from collections import deque
import numpy as np
from PIL import Image, ImageDraw, ImageFilter

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
ROMFS = os.path.join(ROOT, "romfs")
SPRITES_DIR = os.path.join(ROMFS, "sprites")
AUDIO_DIR = os.path.join(ROMFS, "audio")
FONTS_DIR = os.path.join(ROMFS, "fonts")

SHEET_HERO = r"C:\Users\exbinario\.gemini\antigravity\brain\5318e34c-1eb0-4740-9759-a423dcd41441\.user_uploaded\media_1795913079691_a5ad9ece.jpg"
SHEET_PLUSH = r"C:\Users\exbinario\.gemini\antigravity\brain\5318e34c-1eb0-4740-9759-a423dcd41441\.user_uploaded\media_1795913086831_f093c471.jpg"


def ensure_dirs():
    for d in (SPRITES_DIR, AUDIO_DIR, FONTS_DIR, os.path.join(ROMFS, "levels")):
        os.makedirs(d, exist_ok=True)


def remove_bg_floodfill(img_rgb, bg_rgb, tol=36):
    """Flood-fill from edges to remove uniform/grid light background while keeping interior whites."""
    arr = np.array(img_rgb.convert("RGBA"), dtype=np.uint8)
    h, w, _ = arr.shape
    r = arr[:, :, 0].astype(np.int16)
    g = arr[:, :, 1].astype(np.int16)
    b = arr[:, :, 2].astype(np.int16)

    br, bg, bb = bg_rgb
    dist = np.abs(r - br) + np.abs(g - bg) + np.abs(b - bb)
    # Also treat very light near-white / light-gray grid lines as background candidate
    lum = (r + g + b) // 3
    sat = np.maximum(np.maximum(r, g), b) - np.minimum(np.minimum(r, g), b)
    is_bg_cand = (dist <= tol * 3) | ((lum >= 220) & (sat <= 26))

    visited = np.zeros((h, w), dtype=bool)
    q = deque()

    for x in range(w):
        if is_bg_cand[0, x]:
            visited[0, x] = True
            q.append((0, x))
        if is_bg_cand[h - 1, x]:
            visited[h - 1, x] = True
            q.append((h - 1, x))
    for y in range(h):
        if is_bg_cand[y, 0] and not visited[y, 0]:
            visited[y, 0] = True
            q.append((y, 0))
        if is_bg_cand[y, w - 1] and not visited[y, w - 1]:
            visited[y, w - 1] = True
            q.append((y, w - 1))

    while q:
        cy, cx = q.popleft()
        for ny, nx in ((cy - 1, cx), (cy + 1, cx), (cy, cx - 1), (cy, cx + 1)):
            if 0 <= ny < h and 0 <= nx < w and not visited[ny, nx] and is_bg_cand[ny, nx]:
                visited[ny, nx] = True
                q.append((ny, nx))

    arr[visited, 3] = 0

    # Soften 1px fringe touching transparent background if very bright
    alpha = arr[:, :, 3]
    fringe = (~visited) & (
        np.roll(visited, 1, axis=0)
        | np.roll(visited, -1, axis=0)
        | np.roll(visited, 1, axis=1)
        | np.roll(visited, -1, axis=1)
    )
    light_fringe = fringe & (lum >= 205) & (sat <= 35)
    arr[light_fringe, 3] = 90

    out = Image.fromarray(arr, "RGBA")
    bbox = out.getbbox()
    if bbox:
        out = out.crop(bbox)
    return out


def keep_large_components(img_rgba, min_ratio=0.05):
    """Remove tiny disconnected text/arrow fragments by keeping connected opaque components >= min_ratio of largest."""
    arr = np.array(img_rgba, dtype=np.uint8)
    h, w, _ = arr.shape
    mask = arr[:, :, 3] > 20
    labels = np.zeros((h, w), dtype=np.int32)
    cur = 0
    sizes = []
    for y in range(h):
        for x in range(w):
            if mask[y, x] and labels[y, x] == 0:
                cur += 1
                q = deque([(y, x)])
                labels[y, x] = cur
                cnt = 0
                while q:
                    cy, cx = q.popleft()
                    cnt += 1
                    for ny in (cy - 1, cy, cy + 1):
                        for nx in (cx - 1, cx, cx + 1):
                            if 0 <= ny < h and 0 <= nx < w and mask[ny, nx] and labels[ny, nx] == 0:
                                labels[ny, nx] = cur
                                q.append((ny, nx))
                sizes.append(cnt)
    if not sizes:
        return img_rgba
    max_sz = max(sizes)
    keep = {i + 1 for i, sz in enumerate(sizes) if sz >= max_sz * min_ratio}
    keep_mask = np.isin(labels, list(keep))
    arr[~keep_mask, 3] = 0
    out = Image.fromarray(arr, "RGBA")
    bbox = out.getbbox()
    return out.crop(bbox) if bbox else out


def save_sprite(sheet, box, filename, bg_rgb, target_h=None, tol=34, filter_ratio=0.02):
    crop = sheet.crop(box)
    cleaned = remove_bg_floodfill(crop, bg_rgb, tol=tol)
    if filter_ratio > 0:
        cleaned = keep_large_components(cleaned, min_ratio=filter_ratio)
    if target_h is not None and cleaned.height > 0:
        scale = target_h / float(cleaned.height)
        new_w = max(8, int(round(cleaned.width * scale)))
        cleaned = cleaned.resize((new_w, target_h), Image.Resampling.LANCZOS)
    out_path = os.path.join(SPRITES_DIR, filename)
    cleaned.save(out_path, "PNG")
    return cleaned


def extract_all_sprites():
    hero = Image.open(SHEET_HERO).convert("RGB")
    plush = Image.open(SHEET_PLUSH).convert("RGB")

    # Background colors sampled from corners of each sheet
    bg_hero = (249, 245, 232)
    bg_plush = (242, 247, 250)

    # --- ELENA SPRITES (from 1000x750 hero sheet) ---
    # Concept portrait (also used for icon.jpg and title screen)
    elena_portrait = save_sprite(hero, (72, 130, 322, 522), "elena_portrait.png", bg_hero, target_h=280, tol=34, filter_ratio=0.25)

    # Animation row 1: IDLE, RUN1, RUN2, JUMP, FALL
    save_sprite(hero, (345, 165, 470, 340), "elena_idle.png", bg_hero, target_h=96, tol=32, filter_ratio=0.10)
    save_sprite(hero, (475, 168, 588, 340), "elena_run1.png", bg_hero, target_h=96, tol=32, filter_ratio=0.10)
    save_sprite(hero, (590, 168, 702, 340), "elena_run2.png", bg_hero, target_h=96, tol=32, filter_ratio=0.10)
    save_sprite(hero, (705, 160, 828, 338), "elena_jump.png", bg_hero, target_h=96, tol=32, filter_ratio=0.10)
    save_sprite(hero, (830, 168, 955, 340), "elena_fall.png", bg_hero, target_h=96, tol=32, filter_ratio=0.10)

    # Animation row 2: ATTACK, CROUCH, HURT, VICTORY
    save_sprite(hero, (340, 372, 470, 540), "elena_attack.png", bg_hero, target_h=96, tol=32, filter_ratio=0.03)
    save_sprite(hero, (470, 392, 568, 540), "elena_crouch.png", bg_hero, target_h=82, tol=32, filter_ratio=0.10)
    save_sprite(hero, (688, 392, 825, 540), "elena_hurt.png", bg_hero, target_h=90, tol=32, filter_ratio=0.03)
    save_sprite(hero, (828, 372, 955, 540), "elena_victory.png", bg_hero, target_h=98, tol=32, filter_ratio=0.03)

    # Items from hero sheet
    save_sprite(hero, (58, 610, 138, 678), "item_rattle.png", bg_hero, target_h=48, tol=32, filter_ratio=0.15)
    save_sprite(hero, (162, 612, 238, 678), "item_milk.png", bg_hero, target_h=52, tol=32, filter_ratio=0.15)

    # --- ENEMIES (from 1000x750 plush sheet, left side) ---
    # Chompy Bear
    save_sprite(plush, (186, 205, 272, 310), "enemy_chompy_patrol.png", bg_plush, target_h=84, tol=30, filter_ratio=0.10)
    save_sprite(plush, (278, 208, 382, 310), "enemy_chompy_bite.png", bg_plush, target_h=84, tol=30, filter_ratio=0.05)
    save_sprite(plush, (384, 210, 480, 310), "enemy_chompy_defeated.png", bg_plush, target_h=78, tol=30, filter_ratio=0.03)

    # Spiky Bunny
    save_sprite(plush, (220, 392, 326, 492), "enemy_bunny_hop.png", bg_plush, target_h=74, tol=30, filter_ratio=0.10)
    save_sprite(plush, (340, 405, 442, 492), "enemy_bunny_roll.png", bg_plush, target_h=66, tol=30, filter_ratio=0.06)

    # Shadow Kitty
    save_sprite(plush, (44, 535, 168, 668), "enemy_kitty_idle.png", bg_plush, target_h=72, tol=30, filter_ratio=0.10)
    save_sprite(plush, (168, 574, 282, 654), "enemy_kitty_pounce.png", bg_plush, target_h=68, tol=30, filter_ratio=0.10)

    # Flying Bat-Toy
    save_sprite(plush, (288, 572, 388, 632), "enemy_bat_flap.png", bg_plush, target_h=60, tol=30, filter_ratio=0.10)
    save_sprite(plush, (388, 572, 486, 626), "enemy_bat_dive.png", bg_plush, target_h=60, tol=30, filter_ratio=0.10)

    # --- ALLIES (from 1000x750 plush sheet, right side) ---
    # Mr. Honey Bear
    save_sprite(plush, (526, 155, 670, 340), "ally_honey_idle.png", bg_plush, target_h=104, tol=30, filter_ratio=0.15)
    save_sprite(plush, (785, 212, 875, 316), "ally_honey_launch.png", bg_plush, target_h=104, tol=30, filter_ratio=0.15)

    # Tiny Chick
    save_sprite(plush, (525, 526, 620, 614), "ally_chick_idle.png", bg_plush, target_h=58, tol=30, filter_ratio=0.15)
    save_sprite(plush, (638, 562, 718, 650), "ally_chick_carry.png", bg_plush, target_h=58, tol=30, filter_ratio=0.10)

    # Stitched Elephant
    save_sprite(plush, (760, 566, 882, 666), "ally_elephant.png", bg_plush, target_h=92, tol=30, filter_ratio=0.20)

    # Stuffing / Cotton Fluff Drop
    save_sprite(plush, (345, 686, 396, 732), "item_cotton.png", bg_plush, target_h=40, tol=30, filter_ratio=0.15)

    # --- NRO ICON (256x256 JPEG) ---
    icon = Image.new("RGB", (256, 256), (255, 224, 236))
    draw = ImageDraw.Draw(icon)
    # Soft pastel radial-like backdrop
    for r in range(180, 10, -4):
        c_r = min(255, 255 - int((180 - r) * 0.05))
        c_g = min(255, 215 + int((180 - r) * 0.22))
        c_b = min(255, 235 + int((180 - r) * 0.12))
        draw.ellipse((128 - r, 128 - r, 128 + r, 128 + r), fill=(c_r, c_g, c_b))
    # Border stitches
    draw.rounded_rectangle((8, 8, 247, 247), radius=24, outline=(255, 130, 175), width=6)
    p = elena_portrait.copy()
    p.thumbnail((224, 224), Image.Resampling.LANCZOS)
    icon.paste(p, ((256 - p.width) // 2, (256 - p.height) // 2 + 8), p)
    icon.save(os.path.join(ROOT, "icon.jpg"), "JPEG", quality=92)

    return elena_portrait


def generate_ui_and_tiles(elena_portrait):
    # 1. Heart full & empty (36x36)
    for name, fill_c, out_c in [
        ("heart_full.png", (245, 72, 112, 255), (150, 25, 58, 255)),
        ("heart_empty.png", (90, 75, 92, 160), (55, 45, 60, 210)),
    ]:
        img = Image.new("RGBA", (36, 36), (0, 0, 0, 0))
        d = ImageDraw.Draw(img)
        d.ellipse((3, 5, 19, 21), fill=fill_c, outline=out_c, width=2)
        d.ellipse((17, 5, 33, 21), fill=fill_c, outline=out_c, width=2)
        d.polygon([(4, 15), (32, 15), (18, 33)], fill=fill_c)
        d.line([(4, 15), (18, 33), (32, 15)], fill=out_c, width=2)
        if name == "heart_full.png":
            d.ellipse((8, 9, 13, 14), fill=(255, 215, 225, 230))
        img.save(os.path.join(SPRITES_DIR, name), "PNG")

    # 2. Star coin (36x36)
    star = Image.new("RGBA", (36, 36), (0, 0, 0, 0))
    d = ImageDraw.Draw(star)
    pts = []
    for i in range(10):
        ang = -math.pi / 2 + i * math.pi / 5
        rad = 15 if i % 2 == 0 else 7
        pts.append((18 + rad * math.cos(ang), 18 + rad * math.sin(ang)))
    d.polygon(pts, fill=(255, 220, 72, 255), outline=(190, 128, 20, 255))
    d.ellipse((14, 14, 22, 22), fill=(255, 246, 170, 220))
    star.save(os.path.join(SPRITES_DIR, "star_coin.png"), "PNG")

    # 3. Goal Flag (72x144)
    flag = Image.new("RGBA", (72, 144), (0, 0, 0, 0))
    d = ImageDraw.Draw(flag)
    # Pole
    d.rounded_rectangle((10, 16, 20, 142), radius=4, fill=(235, 195, 120, 255), outline=(135, 92, 42, 255), width=2)
    d.ellipse((6, 4, 24, 22), fill=(255, 220, 75, 255), outline=(170, 118, 22, 255), width=2)
    # Quilted pink pennant
    d.polygon([(20, 22), (68, 42), (20, 66)], fill=(255, 110, 165, 255), outline=(168, 42, 92, 255))
    # Star on pennant
    s_pts = []
    for i in range(10):
        ang = -math.pi / 2 + i * math.pi / 5
        rad = 10 if i % 2 == 0 else 4.5
        s_pts.append((38 + rad * math.cos(ang), 43 + rad * math.sin(ang)))
    d.polygon(s_pts, fill=(255, 238, 120, 255))
    flag.save(os.path.join(SPRITES_DIR, "flag_goal.png"), "PNG")

    # 4. Tiles (48x48 quilted plush aesthetic)
    # Grass top
    t_grass = Image.new("RGBA", (48, 48), (0, 0, 0, 0))
    d = ImageDraw.Draw(t_grass)
    d.rectangle((0, 14, 47, 47), fill=(184, 134, 92, 255))
    # Quilted dirt squares
    d.line([(0, 30), (47, 30)], fill=(156, 108, 70, 255), width=2)
    d.line([(24, 14), (24, 47)], fill=(156, 108, 70, 255), width=2)
    # Plush grass cap
    d.rounded_rectangle((0, 0, 47, 18), radius=6, fill=(108, 204, 112, 255), outline=(58, 138, 66, 255), width=2)
    for x in range(4, 44, 8):
        d.line([(x, 12), (x + 4, 12)], fill=(170, 240, 165, 255), width=2)
    t_grass.save(os.path.join(SPRITES_DIR, "tile_grass.png"), "PNG")

    # Dirt fill
    t_dirt = Image.new("RGBA", (48, 48), (178, 128, 88, 255))
    d = ImageDraw.Draw(t_dirt)
    d.line([(0, 24), (47, 24)], fill=(152, 104, 68, 255), width=2)
    d.line([(24, 0), (24, 47)], fill=(152, 104, 68, 255), width=2)
    for x in range(6, 44, 12):
        d.point((x, 12), fill=(210, 165, 122, 255))
        d.point((x + 4, 36), fill=(210, 165, 122, 255))
    t_dirt.save(os.path.join(SPRITES_DIR, "tile_dirt.png"), "PNG")

    # Wooden bridge plank (one-way platform)
    t_bridge = Image.new("RGBA", (48, 48), (0, 0, 0, 0))
    d = ImageDraw.Draw(t_bridge)
    d.rounded_rectangle((0, 2, 47, 20), radius=5, fill=(212, 152, 88, 255), outline=(124, 78, 36, 255), width=2)
    d.line([(16, 4), (16, 18)], fill=(140, 90, 42, 255), width=2)
    d.line([(32, 4), (32, 18)], fill=(140, 90, 42, 255), width=2)
    # Rope ties
    d.ellipse((5, 7, 11, 13), fill=(245, 224, 168, 255), outline=(140, 90, 42, 255))
    d.ellipse((37, 7, 43, 13), fill=(245, 224, 168, 255), outline=(140, 90, 42, 255))
    t_bridge.save(os.path.join(SPRITES_DIR, "tile_bridge.png"), "PNG")

    # Plush cushion block (solid elevated platform)
    t_block = Image.new("RGBA", (48, 48), (0, 0, 0, 0))
    d = ImageDraw.Draw(t_block)
    d.rounded_rectangle((1, 1, 46, 46), radius=10, fill=(248, 178, 206, 255), outline=(176, 88, 128, 255), width=3)
    d.rounded_rectangle((8, 8, 39, 39), radius=6, outline=(255, 224, 236, 255), width=2)
    d.ellipse((20, 20, 28, 28), fill=(255, 235, 135, 255), outline=(196, 136, 42, 255))
    t_block.save(os.path.join(SPRITES_DIR, "tile_block.png"), "PNG")

    # 5. Title Background (1280x720)
    bg = Image.new("RGB", (1280, 720), (170, 224, 255))
    d = ImageDraw.Draw(bg)
    # Sky gradient
    for y in range(720):
        t = y / 719.0
        r = int(146 + (255 - 146) * t * 0.75)
        g = int(212 + (242 - 212) * t * 0.85)
        b = int(255 - 12 * t)
        d.line([(0, y), (1280, y)], fill=(r, g, b))
    # Soft sun
    d.ellipse((980, 50, 1140, 210), fill=(255, 245, 175))
    d.ellipse((1000, 70, 1120, 190), fill=(255, 252, 215))
    # Fluffy clouds
    for cx, cy, s in [(180, 130, 1.0), (540, 95, 0.85), (860, 145, 0.9), (1140, 220, 0.7)]:
        for dx, dy, rad in [(-45, 10, 36), (0, -8, 48), (48, 8, 38), (0, 16, 42)]:
            rr = int(rad * s)
            x0 = int(cx + dx * s - rr)
            y0 = int(cy + dy * s - rr)
            d.ellipse((x0, y0, x0 + rr * 2, y0 + rr * 2), fill=(255, 255, 255))
    # Rolling pastel hills
    d.ellipse((-160, 440, 760, 860), fill=(154, 224, 148))
    d.ellipse((480, 420, 1460, 880), fill=(134, 212, 136))
    d.ellipse((120, 520, 1180, 920), fill=(116, 198, 118))
    # Decorative stitched hill border
    for x in range(40, 1240, 32):
        d.line([(x, 590), (x + 16, 590)], fill=(230, 255, 225), width=3)
    # Paste Elena portrait on the right side of the title screen
    ep = elena_portrait.copy()
    ep.thumbnail((340, 360), Image.Resampling.LANCZOS)
    bg.paste(ep, (880, 285), ep)
    bg.save(os.path.join(SPRITES_DIR, "title_bg.png"), "PNG")


def write_wav(path, samples, sample_rate=22050):
    arr = np.clip(samples, -1.0, 1.0)
    pcm = (arr * 32767.0).astype(np.int16)
    with wave.open(path, "wb") as wf:
        wf.setnchannels(1)
        wf.setsampwidth(2)
        wf.setframerate(sample_rate)
        wf.writeframes(pcm.tobytes())


def synth_note(freq, dur, sr=22050, wave_type="triangle", vol=0.35):
    n = int(sr * dur)
    t = np.linspace(0, dur, n, endpoint=False)
    if freq <= 0:
        return np.zeros(n, dtype=np.float32)
    phase = 2.0 * np.pi * freq * t
    if wave_type == "sine":
        sig = np.sin(phase)
    elif wave_type == "square":
        sig = np.sign(np.sin(phase)) * 0.6
    elif wave_type == "musicbox":
        sig = 0.7 * np.sin(phase) + 0.25 * np.sin(2 * phase) + 0.08 * np.sin(3 * phase)
    else:  # triangle
        sig = (2.0 / np.pi) * np.arcsin(np.sin(phase))
    # Envelope
    atk = min(int(0.012 * sr), n // 4)
    rel = min(int(0.08 * sr), n // 2)
    env = np.ones(n, dtype=np.float32)
    if atk > 0:
        env[:atk] = np.linspace(0, 1, atk)
    if rel > 0:
        env[-rel:] = np.linspace(1, 0, rel)
    if wave_type == "musicbox":
        env *= np.exp(-3.2 * t / max(dur, 0.05))
    return (sig * env * vol).astype(np.float32)


def generate_audio():
    sr = 22050
    notes = {
        "C4": 261.63, "D4": 293.66, "E4": 329.63, "F4": 349.23, "G4": 392.00, "A4": 440.00, "B4": 493.88,
        "C5": 523.25, "D5": 587.33, "E5": 659.25, "F5": 698.46, "G5": 783.99, "A5": 880.00, "C6": 1046.50,
        "R": 0.0,
    }

    # 1. Menu BGM (gentle music-box lullaby, ~8 sec loop)
    menu_mel = [
        ("E5", 0.4), ("G5", 0.4), ("A5", 0.4), ("G5", 0.4),
        ("F5", 0.4), ("E5", 0.4), ("D5", 0.8),
        ("C5", 0.4), ("E5", 0.4), ("G5", 0.4), ("E5", 0.4),
        ("D5", 0.4), ("C5", 0.4), ("C5", 0.8),
        ("A5", 0.4), ("G5", 0.4), ("F5", 0.4), ("E5", 0.4),
        ("F5", 0.4), ("E5", 0.4), ("D5", 0.8),
    ]
    menu_buf = np.concatenate([synth_note(notes[k], d, sr, "musicbox", 0.35) for k, d in menu_mel])
    write_wav(os.path.join(AUDIO_DIR, "bgm_menu.wav"), menu_buf, sr)

    # 2. Level 1 BGM (cheerful bouncy meadow loop, ~9.6 sec)
    lvl_mel = [
        ("C5", 0.2), ("E5", 0.2), ("G5", 0.2), ("E5", 0.2), ("A5", 0.3), ("G5", 0.3), ("E5", 0.2),
        ("F5", 0.2), ("D5", 0.2), ("G5", 0.2), ("F5", 0.2), ("E5", 0.4), ("C5", 0.4),
        ("D5", 0.2), ("F5", 0.2), ("A5", 0.2), ("G5", 0.2), ("E5", 0.3), ("C5", 0.3), ("D5", 0.2),
        ("E5", 0.2), ("G5", 0.2), ("C6", 0.4), ("G5", 0.4), ("R", 0.2),
        ("C5", 0.2), ("E5", 0.2), ("G5", 0.2), ("A5", 0.2), ("G5", 0.2), ("E5", 0.2), ("D5", 0.2), ("C5", 0.2),
        ("F5", 0.2), ("A5", 0.2), ("G5", 0.2), ("F5", 0.2), ("E5", 0.2), ("D5", 0.2), ("C5", 0.4),
    ]
    lvl_bass = [
        ("C4", 0.4), ("G4", 0.4), ("A4", 0.4), ("G4", 0.4),
        ("F4", 0.4), ("G4", 0.4), ("C4", 0.4), ("G4", 0.4),
        ("D4", 0.4), ("G4", 0.4), ("C4", 0.4), ("G4", 0.4),
        ("C4", 0.4), ("E4", 0.4), ("G4", 0.4), ("G4", 0.4),
        ("C4", 0.4), ("G4", 0.4), ("A4", 0.4), ("E4", 0.4),
        ("F4", 0.4), ("G4", 0.4), ("C4", 0.4), ("G4", 0.4),
    ]
    mel_s = np.concatenate([synth_note(notes[k], d, sr, "triangle", 0.30) for k, d in lvl_mel])
    bas_s = np.concatenate([synth_note(notes[k], d, sr, "sine", 0.22) for k, d in lvl_bass])
    L = min(len(mel_s), len(bas_s))
    write_wav(os.path.join(AUDIO_DIR, "bgm_level1.wav"), mel_s[:L] + bas_s[:L], sr)

    # 3. SFX
    def sweep(f0, f1, dur, vol=0.45, mode="sine"):
        n = int(sr * dur)
        t = np.linspace(0, dur, n, endpoint=False)
        freqs = np.linspace(f0, f1, n)
        phase = 2.0 * np.pi * np.cumsum(freqs) / sr
        sig = np.sin(phase) if mode == "sine" else (2.0 / np.pi) * np.arcsin(np.sin(phase))
        env = np.linspace(1.0, 0.0, n)
        return (sig * env * vol).astype(np.float32)

    write_wav(os.path.join(AUDIO_DIR, "sfx_jump.wav"), sweep(320, 760, 0.16, 0.42, "triangle"), sr)
    write_wav(os.path.join(AUDIO_DIR, "sfx_attack.wav"), sweep(880, 420, 0.14, 0.42, "sine"), sr)
    write_wav(os.path.join(AUDIO_DIR, "sfx_coin.wav"),
              np.concatenate([synth_note(987.77, 0.06, sr, "musicbox", 0.45),
                              synth_note(1318.51, 0.16, sr, "musicbox", 0.45)]), sr)
    write_wav(os.path.join(AUDIO_DIR, "sfx_cotton.wav"), sweep(520, 960, 0.14, 0.38, "sine"), sr)
    write_wav(os.path.join(AUDIO_DIR, "sfx_milk.wav"),
              np.concatenate([synth_note(523.25, 0.08, sr, "sine", 0.42),
                              synth_note(659.25, 0.08, sr, "sine", 0.42),
                              synth_note(783.99, 0.16, sr, "sine", 0.42)]), sr)
    write_wav(os.path.join(AUDIO_DIR, "sfx_hurt.wav"), sweep(300, 110, 0.24, 0.50, "triangle"), sr)
    write_wav(os.path.join(AUDIO_DIR, "sfx_enemy_defeat.wav"), sweep(620, 180, 0.18, 0.45, "triangle"), sr)
    write_wav(os.path.join(AUDIO_DIR, "sfx_bounce.wav"), sweep(240, 980, 0.26, 0.48, "sine"), sr)
    write_wav(os.path.join(AUDIO_DIR, "sfx_checkpoint.wav"),
              np.concatenate([synth_note(523.25, 0.09, sr, "musicbox", 0.45),
                              synth_note(659.25, 0.09, sr, "musicbox", 0.45),
                              synth_note(783.99, 0.09, sr, "musicbox", 0.45),
                              synth_note(1046.50, 0.25, sr, "musicbox", 0.45)]), sr)
    write_wav(os.path.join(AUDIO_DIR, "sfx_victory.wav"),
              np.concatenate([synth_note(523.25, 0.12, sr, "triangle", 0.45),
                              synth_note(659.25, 0.12, sr, "triangle", 0.45),
                              synth_note(783.99, 0.12, sr, "triangle", 0.45),
                              synth_note(1046.50, 0.45, sr, "triangle", 0.48)]), sr)
    write_wav(os.path.join(AUDIO_DIR, "sfx_ui_move.wav"), synth_note(660, 0.05, sr, "sine", 0.30), sr)
    write_wav(os.path.join(AUDIO_DIR, "sfx_ui_select.wav"),
              np.concatenate([synth_note(660, 0.05, sr, "sine", 0.35),
                              synth_note(880, 0.10, sr, "sine", 0.35)]), sr)


def copy_font():
    candidates = [
        r"C:\Windows\Fonts\comicbd.ttf",
        r"C:\Windows\Fonts\segoeuib.ttf",
        r"C:\Windows\Fonts\arialbd.ttf",
    ]
    for c in candidates:
        if os.path.exists(c):
            shutil.copy2(c, os.path.join(FONTS_DIR, "font.ttf"))
            print("Copied font:", c)
            return
    raise RuntimeError("No TTF font found on Windows!")


def main():
    ensure_dirs()
    elena_portrait = extract_all_sprites()
    generate_ui_and_tiles(elena_portrait)
    generate_audio()
    copy_font()
    print("All assets built successfully in:", ROMFS)


if __name__ == "__main__":
    main()
