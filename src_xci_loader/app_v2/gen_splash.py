#!/usr/bin/env python3
"""
gen_splash.py — Extrae exactamente los primeros 6.0 segundos de splash screen.mp4
y empaqueta un contenedor MJPEG compacto (VSP1) optimizado para decodificacion
a 60 FPS en Nintendo Switch (RomFS: romfs:/splash.vsp).
"""
import io
import os
import struct
import sys

import cv2
from PIL import Image

DEFAULT_INPUT = r"C:\Users\exbinario\Downloads\splash screen.mp4"
SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
DEFAULT_OUTPUT = os.path.join(SCRIPT_DIR, "romfs", "splash.vsp")

TARGET_W = 640
TARGET_H = 360
MAX_DURATION_SEC = 6.0
JPEG_QUALITY = 86


def main():
    src_path = sys.argv[1] if len(sys.argv) > 1 else DEFAULT_INPUT
    dst_path = sys.argv[2] if len(sys.argv) > 2 else DEFAULT_OUTPUT

    if not os.path.isfile(src_path):
        raise FileNotFoundError(f"Video no encontrado: {src_path}")

    cap = cv2.VideoCapture(src_path)
    if not cap.isOpened():
        raise RuntimeError(f"No se pudo abrir el video: {src_path}")

    fps = cap.get(cv2.CAP_PROP_FPS)
    if fps <= 0.0:
        fps = 24.0
    fps_num = int(round(fps))
    fps_den = 1
    max_frames = int(round(MAX_DURATION_SEC * fps_num / fps_den))

    frames_jpeg = []
    for _ in range(max_frames):
        ok, bgr = cap.read()
        if not ok:
            break
        rgb = cv2.cvtColor(bgr, cv2.COLOR_BGR2RGB)
        im = Image.fromarray(rgb)
        if im.size != (TARGET_W, TARGET_H):
            im = im.resize((TARGET_W, TARGET_H), Image.Resampling.LANCZOS)
        buf = io.BytesIO()
        # Baseline JPEG 4:2:0 estricto (100% compatible con nanojpeg.h)
        im.save(
            buf,
            format="JPEG",
            quality=JPEG_QUALITY,
            subsampling=2,
            progressive=False,
            optimize=False,
        )
        frames_jpeg.append(buf.getvalue())

    cap.release()

    if not frames_jpeg:
        raise RuntimeError("No se extrajeron cuadros del video.")

    os.makedirs(os.path.dirname(dst_path), exist_ok=True)

    n = len(frames_jpeg)
    header_size = 16
    table_size = (n + 1) * 4
    cur_off = header_size + table_size
    offsets = []
    for fj in frames_jpeg:
        offsets.append(cur_off)
        cur_off += len(fj)
    offsets.append(cur_off)

    with open(dst_path, "wb") as f:
        # Magic 'VSP1', width, height, fps_num, fps_den, frame_count
        f.write(struct.pack("<4sHHHHI", b"VSP1", TARGET_W, TARGET_H, fps_num, fps_den, n))
        for off in offsets:
            f.write(struct.pack("<I", off))
        for fj in frames_jpeg:
            f.write(fj)

    total_bytes = os.path.getsize(dst_path)
    max_frame_sz = max(len(x) for x in frames_jpeg)
    print(
        f"[OK] {dst_path}: {n} frames ({n / (fps_num / fps_den):.2f}s @ {fps_num}fps), "
        f"{TARGET_W}x{TARGET_H}, total={total_bytes / (1024 * 1024):.2f} MB, max_frame={max_frame_sz} B"
    )


if __name__ == "__main__":
    main()
