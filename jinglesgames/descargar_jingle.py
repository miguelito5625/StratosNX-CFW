#!/usr/bin/env python3
"""
Gestor y conversor de jingles/sonidos cortos por TitleID para HomeNX (XCIFlow).

Formato optimo de salida para HomeNX (SDL2_mixer + vorbisidec / Tremor):
  - Contenedor/codec : Ogg Vorbis (.ogg), libvorbis -q:a 4 (~112-128 kbps VBR)
  - Frecuencia       : 44100 Hz (coincide 1:1 con Mix_OpenAudio en HomeNX)
  - Canales          : 2 (Estereo)
  - Procesado        : Recorte de silencio inicial/final, duracion maxima acotada,
                       normalizacion equilibrada (-14 dBFS RMS, pico max -1.5 dBFS)
                       y fade-in/fade-out limpio sin chasquidos.
  - Nombre archivo   : <BASETITLEID>.ogg (16 digitos hex en MAYUSCULAS, terminado en 000)

Uso rapido:
  python jinglesgames/descargar_jingle.py scan "F:\\games"
  python jinglesgames/descargar_jingle.py search "Mario Kart 8"
  python jinglesgames/descargar_jingle.py download 0100152000022000 --name "Mario Kart 8 Deluxe" --url "https://www.myinstants.com/media/sounds/mariostart.mp3"
  python jinglesgames/descargar_jingle.py download 0100152000022000 --name "Mario Kart 8 Deluxe" --file "mi_sonido.wav"
  python jinglesgames/descargar_jingle.py verify
"""

from __future__ import annotations

import argparse
import hashlib
import html
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import urllib.parse
from datetime import datetime, timezone
from pathlib import Path
from typing import Any

import numpy as np
import requests

SCRIPT_DIR = Path(__file__).resolve().parent
CATALOG_JSON = SCRIPT_DIR / "catalog.json"
CATALOG_TSV = SCRIPT_DIR / "catalog.tsv"

TARGET_SR = 44100
TARGET_CH = 2
DEFAULT_MAX_DUR = 2.8  # segundos: jingle breve ideal tras animacion de insercion
USER_AGENT = "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0 Safari/537.36"

TID_RE = re.compile(r"\[([0-9A-Fa-f]{16})\]")
TID_ANY_RE = re.compile(r"\b(0100[0-9A-Fa-f]{12})\b")
GAME_EXTS = {".xci", ".xc0", ".nsp", ".nsz", ".xcz"}


def get_ffmpeg() -> str:
    """Devuelve la ruta al ejecutable de ffmpeg (PATH del sistema o imageio-ffmpeg)."""
    sys_ffmpeg = shutil.which("ffmpeg")
    if sys_ffmpeg:
        return sys_ffmpeg
    try:
        import imageio_ffmpeg  # type: ignore

        return imageio_ffmpeg.get_ffmpeg_exe()
    except Exception as exc:
        raise RuntimeError(
            "No se encontro ffmpeg en PATH ni imageio-ffmpeg. "
            "Instala con: python -m pip install imageio-ffmpeg"
        ) from exc


def normalize_base_tid(raw: str) -> str:
    """Normaliza un TitleID de 16 digitos hex a BaseTitleID (terminado en 000)."""
    tid = raw.strip().upper()
    if not re.fullmatch(r"[0-9A-F]{16}", tid):
        raise ValueError(f"TitleID invalido (se esperan 16 hex): {raw!r}")
    val = int(tid, 16) & ~0xFFF
    return f"{val:016X}"


def clean_game_name_from_filename(filename: str) -> str:
    """Extrae un nombre legible de juego a partir de un nombre de archivo XCI/NSP."""
    stem = Path(filename).stem
    # Quitar corchetes [TitleID], [v...], [US], etc. y parentesis finales (1G+1U+...)
    cleaned = re.sub(r"\s*\[[^\]]*\]", "", stem)
    cleaned = re.sub(r"\s*\(\d+G(?:\+\d+[UD])*\)\s*$", "", cleaned, flags=re.IGNORECASE)
    cleaned = re.sub(r"\(TM\)|\(R\)|™|®", "", cleaned, flags=re.IGNORECASE)
    cleaned = cleaned.replace("\u2019", "'")
    cleaned = re.sub(r"\s+", " ", cleaned).strip(" -_")
    return cleaned or stem


def scan_games_dir(games_dir: Path) -> list[dict[str, Any]]:
    """Escanea una carpeta buscando juegos Switch y deduplica por BaseTitleID."""
    if not games_dir.exists():
        raise FileNotFoundError(f"No existe la carpeta: {games_dir}")

    by_tid: dict[str, dict[str, Any]] = {}
    for path in sorted(games_dir.rglob("*")):
        if not path.is_file():
            continue
        if path.suffix.lower() not in GAME_EXTS:
            continue
        m = TID_RE.search(path.name) or TID_ANY_RE.search(path.name)
        if not m:
            continue
        base_tid = normalize_base_tid(m.group(1))
        name = clean_game_name_from_filename(path.name)
        if base_tid not in by_tid:
            by_tid[base_tid] = {
                "title_id": base_tid,
                "name": name,
                "files": [path.name],
            }
        else:
            by_tid[base_tid]["files"].append(path.name)
            # Preferir el nombre mas corto/canonico (ej. sin sufijos de mod como CTGPDX)
            if len(name) < len(by_tid[base_tid]["name"]):
                by_tid[base_tid]["name"] = name

    return sorted(by_tid.values(), key=lambda x: x["name"].lower())


def search_myinstants(query: str, limit: int = 12) -> list[dict[str, str]]:
    """Busca sonidos cortos en MyInstants y devuelve titulo + URL directa de audio."""
    url = "https://www.myinstants.com/en/search/?name=" + urllib.parse.quote_plus(query)
    resp = requests.get(url, headers={"User-Agent": USER_AGENT}, timeout=20)
    if resp.status_code == 404:
        return []
    resp.raise_for_status()
    text = resp.text

    # Cada tarjeta contiene onclick="play('/media/sounds/...mp3', ...)" y un enlace .instant-link
    results: list[dict[str, str]] = []
    seen: set[str] = set()
    block_re = re.compile(
        r"play\('(/media/sounds/[^']+)'[^)]*\).*?class=\"instant-link[^\"]*\"[^>]*>(.*?)</a>",
        re.DOTALL,
    )
    for mp3_rel, raw_title in block_re.findall(text):
        full_url = "https://www.myinstants.com" + mp3_rel
        if full_url in seen:
            continue
        seen.add(full_url)
        title = html.unescape(re.sub(r"<[^>]+>", "", raw_title)).strip()
        results.append(
            {
                "source": "myinstants",
                "title": title,
                "url": full_url,
            }
        )
        if len(results) >= limit:
            break
    return results


def search_archive(query: str, limit: int = 8) -> list[dict[str, str]]:
    """Busca audios en Internet Archive via API publica JSON."""
    params = {
        "q": f"({query}) AND mediatype:(audio)",
        "fl[]": ["identifier", "title"],
        "rows": str(limit),
        "output": "json",
    }
    resp = requests.get(
        "https://archive.org/advancedsearch.php",
        params=params,
        headers={"User-Agent": USER_AGENT},
        timeout=20,
    )
    resp.raise_for_status()
    docs = resp.json().get("response", {}).get("docs", [])
    out: list[dict[str, str]] = []
    for d in docs:
        ident = d.get("identifier", "")
        title = d.get("title", ident)
        if isinstance(title, list):
            title = title[0] if title else ident
        if ident:
            out.append(
                {
                    "source": "archive.org",
                    "title": str(title),
                    "url": f"https://archive.org/details/{ident}",
                    "identifier": ident,
                }
            )
    return out


def resolve_audio_url(url: str) -> str:
    """Resuelve paginas de MyInstants (/en/instant/...) a su MP3 directo si hace falta."""
    if "myinstants.com" in url and "/media/sounds/" not in url:
        resp = requests.get(url, headers={"User-Agent": USER_AGENT}, timeout=20)
        resp.raise_for_status()
        m = re.search(r"(/media/sounds/[^'\"\s]+\.(?:mp3|ogg|wav))", resp.text, re.IGNORECASE)
        if not m:
            raise RuntimeError(f"No se encontro archivo de audio directo en: {url}")
        return "https://www.myinstants.com" + m.group(1)
    return url


def download_to_temp(url: str, tmp_dir: Path) -> Path:
    """Descarga un archivo de audio a una ruta temporal validando que no sea HTML."""
    direct_url = resolve_audio_url(url)
    resp = requests.get(direct_url, headers={"User-Agent": USER_AGENT}, timeout=30, stream=True)
    resp.raise_for_status()

    ctype = resp.headers.get("Content-Type", "").lower()
    if "text/html" in ctype:
        raise RuntimeError(f"La URL devolvio HTML en lugar de audio ({direct_url})")

    parsed_path = urllib.parse.urlparse(direct_url).path
    ext = Path(parsed_path).suffix.lower()
    if ext not in {".mp3", ".wav", ".ogg", ".opus", ".flac", ".m4a", ".aac", ".webm"}:
        ext = ".audio"
    dst = tmp_dir / f"raw_input{ext}"
    total = 0
    with open(dst, "wb") as f:
        for chunk in resp.iter_content(chunk_size=65536):
            if chunk:
                f.write(chunk)
                total += len(chunk)
    if total < 512:
        raise RuntimeError(f"Archivo descargado demasiado pequeno ({total} bytes): {direct_url}")
    return dst


def convert_to_homenx_ogg(
    input_path: Path,
    output_path: Path,
    start_sec: float = 0.0,
    max_dur: float = DEFAULT_MAX_DUR,
    fade_out_sec: float = 0.22,
    trim_silence: bool = True,
    quality: float = 4.0,
) -> dict[str, Any]:
    """
    Convierte cualquier audio al formato optimo para HomeNX (XCIFlow):
      OGG Vorbis (libvorbis), 44100 Hz, 2 canales (estereo), normalizado y limpio.
    """
    ffmpeg = get_ffmpeg()

    # 1. Decodificar a PCM float32 estereo 44.1 kHz
    decode_cmd = [ffmpeg, "-v", "error", "-y"]
    if start_sec > 0.0:
        decode_cmd += ["-ss", f"{start_sec:.3f}"]
    decode_cmd += [
        "-i",
        str(input_path),
        "-vn",
        "-ac",
        str(TARGET_CH),
        "-ar",
        str(TARGET_SR),
        "-f",
        "f32le",
        "pipe:1",
    ]
    dec = subprocess.run(decode_cmd, capture_output=True)
    if dec.returncode != 0 or not dec.stdout:
        err = dec.stderr.decode("utf-8", errors="replace").strip()
        raise RuntimeError(f"Error al decodificar {input_path}: {err}")

    samples = np.frombuffer(dec.stdout, dtype=np.float32)
    n_frames = samples.size // TARGET_CH
    if n_frames < int(TARGET_SR * 0.08):
        raise RuntimeError("El audio decodificado es demasiado corto (< 80 ms)")
    audio = samples[: n_frames * TARGET_CH].reshape((n_frames, TARGET_CH)).copy()

    # Eliminar offset DC
    audio -= np.mean(audio, axis=0, keepdims=True)

    # 2. Recorte de silencio inicial y final
    if trim_silence:
        env = np.max(np.abs(audio), axis=1)
        # Umbral -42 dBFS (~0.008) al inicio y -46 dBFS (~0.005) al final
        start_hits = np.flatnonzero(env > 0.008)
        end_hits = np.flatnonzero(env > 0.005)
        if start_hits.size > 0 and end_hits.size > 0:
            s_idx = max(0, int(start_hits[0]) - int(TARGET_SR * 0.006))
            e_idx = min(audio.shape[0], int(end_hits[-1]) + int(TARGET_SR * 0.035))
            if e_idx - s_idx >= int(TARGET_SR * 0.08):
                audio = audio[s_idx:e_idx]

    # 3. Limitar duracion maxima si supera max_dur
    truncated = False
    max_frames = int(round(max_dur * TARGET_SR))
    if max_dur > 0.0 and audio.shape[0] > max_frames:
        audio = audio[:max_frames]
        truncated = True

    # 4. Normalizacion equilibrada (-14 dBFS RMS activo, pico maximo -1.5 dBFS = 0.841)
    frame_energy = np.sqrt(np.mean(audio * audio, axis=1))
    active = frame_energy[frame_energy > 0.01]
    rms = float(np.sqrt(np.mean(active * active))) if active.size > 0 else float(np.sqrt(np.mean(audio * audio)))
    peak = float(np.max(np.abs(audio)))
    if peak < 1e-5:
        raise RuntimeError("El audio resultante esta completamente en silencio")

    target_rms = 10.0 ** (-14.0 / 20.0)   # ~0.1995
    max_peak = 10.0 ** (-1.5 / 20.0)      # ~0.8414
    gain = (target_rms / max(rms, 1e-5))
    gain = min(gain, max_peak / peak)
    # Evitar amplificar ruido excesivo en clips muy suaves (> +18 dB)
    gain = min(gain, 8.0)
    audio *= gain

    # 5. Fade-in limpio (5 ms) y fade-out suave (anti-clic o cierre si se recorto)
    fade_in_n = min(int(TARGET_SR * 0.005), audio.shape[0] // 4)
    if fade_in_n > 1:
        ramp_in = np.linspace(0.0, 1.0, fade_in_n, dtype=np.float32)[:, None]
        audio[:fade_in_n] *= ramp_in

    eff_fade_out = fade_out_sec if truncated else min(0.035, fade_out_sec)
    fade_out_n = min(int(TARGET_SR * eff_fade_out), audio.shape[0] // 2)
    if fade_out_n > 1:
        t = np.linspace(0.0, np.pi * 0.5, fade_out_n, dtype=np.float32)[:, None]
        ramp_out = np.cos(t)  # curva coseno suave
        audio[-fade_out_n:] *= ramp_out

    np.clip(audio, -0.98, 0.98, out=audio)

    # 6. Codificar a OGG Vorbis 44100 Hz estereo via ffmpeg
    output_path.parent.mkdir(parents=True, exist_ok=True)
    encode_cmd = [
        ffmpeg,
        "-v",
        "error",
        "-y",
        "-f",
        "f32le",
        "-ar",
        str(TARGET_SR),
        "-ac",
        str(TARGET_CH),
        "-i",
        "pipe:0",
        "-c:a",
        "libvorbis",
        "-q:a",
        f"{quality:.1f}",
        "-ar",
        str(TARGET_SR),
        "-ac",
        str(TARGET_CH),
        "-map_metadata",
        "-1",
        str(output_path),
    ]
    enc = subprocess.run(encode_cmd, input=audio.astype(np.float32).tobytes(), capture_output=True)
    if enc.returncode != 0 or not output_path.exists():
        err = enc.stderr.decode("utf-8", errors="replace").strip()
        raise RuntimeError(f"Error al codificar OGG {output_path}: {err}")

    duration_sec = round(audio.shape[0] / float(TARGET_SR), 3)
    raw_bytes = output_path.read_bytes()
    sha256 = hashlib.sha256(raw_bytes).hexdigest()
    return {
        "duration_sec": duration_sec,
        "size_bytes": len(raw_bytes),
        "sample_rate": TARGET_SR,
        "channels": TARGET_CH,
        "codec": "vorbis",
        "truncated": truncated,
        "sha256": sha256,
    }


def load_catalog() -> dict[str, dict[str, Any]]:
    if CATALOG_JSON.exists():
        try:
            data = json.loads(CATALOG_JSON.read_text(encoding="utf-8"))
            if isinstance(data, dict):
                return data
        except Exception:
            pass
    return {}


def save_catalog(catalog: dict[str, dict[str, Any]]) -> None:
    ordered = dict(sorted(catalog.items(), key=lambda kv: (kv[1].get("game_name", "").lower(), kv[0])))
    CATALOG_JSON.write_text(json.dumps(ordered, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")

    lines = ["BaseTitleID|Archivo|DuracionSec|TamanoBytes|Juego|Clip|Fuente"]
    for tid, item in ordered.items():
        lines.append(
            "|".join(
                [
                    tid,
                    str(item.get("file", f"{tid}.ogg")),
                    f"{float(item.get('duration_sec', 0.0)):.2f}",
                    str(item.get("size_bytes", 0)),
                    str(item.get("game_name", "")).replace("|", "/"),
                    str(item.get("clip_title", "")).replace("|", "/"),
                    str(item.get("source_url", "")).replace("|", "/"),
                ]
            )
        )
    CATALOG_TSV.write_text("\n".join(lines) + "\n", encoding="utf-8")


def cmd_scan(args: argparse.Namespace) -> int:
    games = scan_games_dir(Path(args.dir))
    print(f"Encontrados {len(games)} BaseTitleID unicos en {args.dir}:\n")
    for i, g in enumerate(games, 1):
        extra = f" (+{len(g['files']) - 1} variante)" if len(g["files"]) > 1 else ""
        print(f"  {i:2d}. {g['title_id']} | {g['name']}{extra}")
    return 0


def cmd_search(args: argparse.Namespace) -> int:
    if args.source == "archive":
        hits = search_archive(args.query, limit=args.limit)
    else:
        hits = search_myinstants(args.query, limit=args.limit)
    if not hits:
        print("Sin resultados.")
        return 1
    for i, h in enumerate(hits, 1):
        print(f"  {i:2d}. [{h['source']}] {h['title']}\n      {h['url']}")
    return 0


def cmd_download(args: argparse.Namespace) -> int:
    tid = normalize_base_tid(args.title_id)
    out_ogg = SCRIPT_DIR / f"{tid}.ogg"

    source_url = args.url or ""
    clip_title = args.clip or ""

    with tempfile.TemporaryDirectory(prefix="jingle_") as tmp:
        tmp_dir = Path(tmp)
        if args.file:
            in_path = Path(args.file)
            if not in_path.exists():
                raise FileNotFoundError(f"Archivo local no encontrado: {in_path}")
            if not source_url:
                source_url = f"local:{in_path.name}"
            if not clip_title:
                clip_title = in_path.stem
        else:
            if not source_url:
                query = args.search or args.name
                if not query:
                    raise ValueError("Debes indicar --url, --file o --search/--name")
                hits = search_myinstants(query, limit=5)
                if not hits:
                    raise RuntimeError(f"No se encontraron resultados en MyInstants para: {query!r}")
                source_url = hits[0]["url"]
                if not clip_title:
                    clip_title = hits[0]["title"]
            else:
                source_url = resolve_audio_url(source_url)
                if not clip_title:
                    clip_title = Path(urllib.parse.urlparse(source_url).path).stem
            in_path = download_to_temp(source_url, tmp_dir)

        info = convert_to_homenx_ogg(
            input_path=in_path,
            output_path=out_ogg,
            start_sec=args.start,
            max_dur=args.max_dur,
            fade_out_sec=args.fade_out,
            trim_silence=not args.keep_silence,
            quality=args.quality,
        )

    catalog = load_catalog()
    catalog[tid] = {
        "title_id": tid,
        "game_name": args.name or catalog.get(tid, {}).get("game_name", ""),
        "file": out_ogg.name,
        "clip_title": clip_title,
        "source_url": source_url,
        "duration_sec": info["duration_sec"],
        "size_bytes": info["size_bytes"],
        "sample_rate": info["sample_rate"],
        "channels": info["channels"],
        "codec": info["codec"],
        "truncated": info["truncated"],
        "sha256": info["sha256"],
        "updated_utc": datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
    }
    save_catalog(catalog)

    print(
        f"OK {tid}.ogg | {catalog[tid]['game_name']} | "
        f"{info['duration_sec']:.2f}s | {info['size_bytes'] / 1024:.1f} KB | "
        f"44100Hz 2ch vorbis | clip: {clip_title}"
    )
    return 0


def cmd_verify(_args: argparse.Namespace) -> int:
    ffmpeg = get_ffmpeg()
    catalog = load_catalog()
    oggs = sorted(SCRIPT_DIR.glob("*.ogg"))
    if not oggs:
        print("No hay archivos .ogg en jinglesgames/.")
        return 1

    ok_count = 0
    for ogg in oggs:
        tid = ogg.stem.upper()
        dec = subprocess.run(
            [ffmpeg, "-v", "error", "-i", str(ogg), "-f", "f32le", "-ar", str(TARGET_SR), "-ac", str(TARGET_CH), "pipe:1"],
            capture_output=True,
        )
        if dec.returncode != 0 or not dec.stdout:
            print(f"ERROR {ogg.name}: no se pudo decodificar")
            continue
        arr = np.frombuffer(dec.stdout, dtype=np.float32)
        dur = (arr.size // TARGET_CH) / float(TARGET_SR)
        peak = float(np.max(np.abs(arr))) if arr.size else 0.0
        rms = float(np.sqrt(np.mean(arr * arr))) if arr.size else 0.0
        game = catalog.get(tid, {}).get("game_name", "(sin catalogo)")
        clip = catalog.get(tid, {}).get("clip_title", "")
        status = "OK" if (dur >= 0.15 and peak >= 0.05) else "WARN"
        if status == "OK":
            ok_count += 1
        print(
            f"  [{status}] {ogg.name} | {dur:4.2f}s | {ogg.stat().st_size / 1024:5.1f} KB | "
            f"peak={peak:.2f} rms={rms:.2f} | {game} ({clip})"
        )
    print(f"\nVerificados: {ok_count}/{len(oggs)} validos.")
    return 0 if ok_count == len(oggs) else 2


def build_parser() -> argparse.ArgumentParser:
    p = argparse.ArgumentParser(description="Descarga y convierte jingles de juegos a OGG optimo para HomeNX XCIFlow.")
    sub = p.add_subparsers(dest="cmd", required=True)

    p_scan = sub.add_parser("scan", help="Escanear carpeta de juegos y listar BaseTitleIDs")
    p_scan.add_argument("dir", help="Carpeta con archivos .xci/.nsp (ej. F:\\games)")
    p_scan.set_defaults(func=cmd_scan)

    p_search = sub.add_parser("search", help="Buscar sonidos cortos en fuentes publicas")
    p_search.add_argument("query", help="Termino de busqueda")
    p_search.add_argument("--source", choices=["myinstants", "archive"], default="myinstants")
    p_search.add_argument("--limit", type=int, default=10)
    p_search.set_defaults(func=cmd_search)

    p_dl = sub.add_parser("download", help="Descargar/convertir sonido para un TitleID a <TITLEID>.ogg")
    p_dl.add_argument("title_id", help="TitleID de 16 digitos hex (se normaliza a BaseTitleID terminado en 000)")
    p_dl.add_argument("--name", default="", help="Nombre comercial del juego")
    p_dl.add_argument("--url", default="", help="URL directa del audio o pagina de MyInstants")
    p_dl.add_argument("--file", default="", help="Archivo de audio local a convertir")
    p_dl.add_argument("--search", default="", help="Si no se pasa --url ni --file, buscar en MyInstants")
    p_dl.add_argument("--clip", default="", help="Descripcion breve del sonido elegido")
    p_dl.add_argument("--start", type=float, default=0.0, help="Segundo inicial de recorte (default: 0.0)")
    p_dl.add_argument("--max-dur", type=float, default=DEFAULT_MAX_DUR, help="Duracion maxima en segundos (default: 2.8)")
    p_dl.add_argument("--fade-out", type=float, default=0.22, help="Duracion del fade-out al recortar (default: 0.22)")
    p_dl.add_argument("--quality", type=float, default=4.0, help="Calidad libvorbis (-q:a, default: 4.0)")
    p_dl.add_argument("--keep-silence", action="store_true", help="No recortar silencios inicial/final")
    p_dl.set_defaults(func=cmd_download)

    p_ver = sub.add_parser("verify", help="Verificar todos los archivos .ogg generados")
    p_ver.set_defaults(func=cmd_verify)

    return p


def main() -> int:
    parser = build_parser()
    args = parser.parse_args()
    return int(args.func(args))


if __name__ == "__main__":
    sys.exit(main())
