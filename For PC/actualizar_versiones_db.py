#!/usr/bin/env python3
"""
actualizar_versiones_db.py — Generador/actualizador en PC de versions_db.tsv
para StratosNX XCI Loader NX.

Combina:
  1. Base oficial comunitaria 16BitWonder/nx-versions (todos los Title IDs Switch con ultima version CNMT).
  2. Diccionario curado de versiones comerciales reales (ej. 4.0.1, 1.4.3, 2.2.0, 13.0.5).
  3. Sobreescrituras manuales del usuario en 'For PC/versiones_comerciales_manual.tsv' (prioridad maxima).

Salida:
  - SD_card_root/switch/XCI Loader NX/versions_db.tsv
  - Si detecta la microSD de la Switch conectada (D:, E:, ... con atmosphere/package3),
    sincroniza automaticamente <SD>:/switch/XCI Loader NX/versions_db.tsv.
"""
import datetime
import hashlib
import os
import shutil
import sys
import urllib.request

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
REPO_ROOT = os.path.dirname(SCRIPT_DIR)
MANUAL_FILE = os.path.join(SCRIPT_DIR, "versiones_comerciales_manual.tsv")
OUT_SD_ROOT = os.path.join(REPO_ROOT, "SD_card_root", "switch", "XCI Loader NX", "versions_db.tsv")

NX_VERSIONS_URL = "https://raw.githubusercontent.com/16BitWonder/nx-versions/master/versions.txt"

# Diccionario curado de versiones comerciales verificadas:
# BaseTitleID (16 hex mayusculas, terminando en 000) -> (VersionComercial, Nombre)
CURATED_COMMERCIAL_VERSIONS = {
    "0100000000010000": ("1.4.1",  "Super Mario Odyssey"),
    "010015100B514000": ("1.2.1",  "Super Mario Bros. Wonder"),
    "0100152000022000": ("4.0.1",  "Mario Kart 8 Deluxe"),
    "010019401051C000": ("1.3.2",  "Mario Strikers: Battle League"),
    "01001F5010DFA000": ("1.1.1",  "Pokemon Legends: Arceus"),
    "010028600EBDA000": ("1.2.0",  "Super Mario 3D World + Bowser's Fury"),
    "01002B00111A2000": ("1.3.0",  "Hyrule Warriors: Age of Calamity"),
    "01002DA013484000": ("1.0.1",  "The Legend of Zelda: Skyward Sword HD"),
    "010036B0034E4000": ("1.1.1",  "Super Mario Party"),
    "01003BC0000A0000": ("5.5.2",  "Splatoon 2"),
    "0100453019AA8000": ("1.0.2",  "Xenoblade Chronicles X: Definitive Edition"),
    "01004A4010FEA000": ("1.2.0",  "Bayonetta 3"),
    "01004D300C5AE000": ("1.0.0",  "Kirby and the Forgotten Land"),
    "0100535012974000": ("1.0.38290", "Hades"),
    "010055D009F78000": ("1.2.0",  "Fire Emblem: Three Houses"),
    "01005CA01580E000": ("1.0.2",  "Persona 5 Royal"),
    "0100633007D48000": ("1.4.3.2", "Hollow Knight"),
    "01006A800016E000": ("13.0.5", "Super Smash Bros. Ultimate"),
    "01006D0017F7A000": ("1.0.1",  "Mario & Luigi: Brothership"),
    "01006F8002326000": ("3.0.2",  "Animal Crossing: New Horizons"),
    "01006FE013472000": ("1.1.1",  "Mario Party Superstars"),
    "010074F013262000": ("3.0.0",  "Xenoblade Chronicles 3"),
    "01007820196A6000": ("1.0.4",  "Red Dead Redemption"),
    "01007EF00011E000": ("1.9.0",  "The Legend of Zelda: Breath of the Wild"),
    "01008CF01BAAC000": ("1.1.0",  "The Legend of Zelda: Echoes of Wisdom"),
    "01008DB008C2C000": ("1.3.2",  "Pokemon Shield"),
    "01008F6008C5E000": ("4.0.0",  "Pokemon Violet"),
    "010093801237C000": ("2.1.0",  "Metroid Dread"),
    "0100965017338000": ("2.4.0",  "Super Mario Party Jamboree"),
    "01009B90006DC000": ("3.0.3",  "Super Mario Maker 2"),
    "01009D901BC56000": ("1.0.1",  "Donkey Kong Country Returns HD"),
    "0100A3D008C5C000": ("4.0.0",  "Pokemon Scarlet"),
    "0100A5C00D162000": ("1.3.4",  "Cuphead"),
    "0100A6301214E000": ("2.0.0",  "Fire Emblem Engage"),
    "0100ABF008968000": ("1.3.2",  "Pokemon Sword"),
    "0100AE00096EA000": ("1.0.1",  "Hyrule Warriors: Definitive Edition"),
    "0100B04011742000": ("16.0.2", "Monster Hunter Rise"),
    "0100B7C00933A000": ("1.1.0",  "Pikmin 4"),
    "0100BC0018138000": ("1.0.1",  "Super Mario RPG"),
    "0100BDE00862A000": ("3.1.0",  "Mario Tennis Aces"),
    "0100BFE00E9CA000": ("4.04",   "The Witcher 3: Wild Hunt - Complete Edition"),
    "0100C1F0051B6000": ("1.0.2",  "Donkey Kong Country: Tropical Freeze"),
    "0100C2500FC20000": ("12.0.1", "Splatoon 3"),
    "0100C9F009F7A000": ("1.0.2",  "Xenoblade Chronicles 2: Torna"),
    "0100D2F00D5C0000": ("1.5.0",  "Nintendo Switch Sports"),
    "0100DCA0064A6000": ("1.4.0",  "Luigi's Mansion 3"),
    "0100E65002BB8000": ("1.6.15", "Stardew Valley"),
    "0100E95004038000": ("2.1.0",  "Xenoblade Chronicles 2"),
    "0100EA80032EA000": ("1.0.1",  "New Super Mario Bros. U Deluxe"),
    "0100ECD018EBE000": ("1.0.1",  "Paper Mario: The Thousand-Year Door"),
    "0100F2C0115B6000": ("1.4.3",  "The Legend of Zelda: Tears of the Kingdom"),
    "0100FF500E34A000": ("1.1.2",  "Xenoblade Chronicles: Definitive Edition"),
    "01006BB00C6F0000": ("1.0.1",  "The Legend of Zelda: Link's Awakening"),
    "010032A012224000": ("1.0.1",  "Luigi's Mansion 2 HD"),
    "010049900F546000": ("1.1.3",  "Pokemon Brilliant Diamond"),
    "0100000011D90000": ("1.1.3",  "Pokemon Shining Pearl"),
    "010003F003A34000": ("1.0.2",  "Pokemon: Let's Go, Pikachu!"),
    "0100187003A36000": ("1.0.2",  "Pokemon: Let's Go, Eevee!"),
    "010099401345E000": ("1.0.1",  "Kirby's Return to Dream Land Deluxe"),
    "0100D71004694000": ("1.21.60", "Minecraft"),
}


def sha256_file(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(65536), b""):
            h.update(chunk)
    return h.hexdigest().upper()


def clean_field(text):
    return (text or "").replace("|", " ").replace("\r", "").replace("\n", " ").strip()


def normalize_base_tid(raw_tid):
    s = (raw_tid or "").strip().upper()
    if len(s) != 16:
        return None
    try:
        val = int(s, 16)
    except ValueError:
        return None
    if val < 0x0100000000010000 or val > 0x01FFFFFFFFFFF000:
        return None
    return f"{val & ~0xFFF:016X}"


def download_nx_versions():
    """Descarga 16BitWonder/nx-versions/versions.txt y devuelve dict BaseTitleID -> latest_cnmt_ver."""
    print(f"[INFO] Descargando lista global de versiones CNMT desde GitHub...")
    req = urllib.request.Request(
        NX_VERSIONS_URL,
        headers={"User-Agent": "StratosNX-XCI-Loader-NX/2.1"}
    )
    cnmt_map = {}
    with urllib.request.urlopen(req, timeout=20) as resp:
        raw = resp.read().decode("utf-8", errors="ignore")
    for line in raw.splitlines():
        line = line.strip()
        if not line or line.startswith("#") or line.lower().startswith("id|"):
            continue
        parts = line.split("|")
        if len(parts) < 2:
            continue
        tid_str = parts[0].strip().upper()
        if len(tid_str) != 16:
            continue
        try:
            tid_val = int(tid_str, 16)
            ver_val = int(parts[1].strip())
        except ValueError:
            continue
        # Solo parches (terminan en 800) con version > 0
        if (tid_val & 0xFFF) != 0x800 or ver_val <= 0:
            continue
        base_tid = f"{tid_val & ~0xFFF:016X}"
        prev = cnmt_map.get(base_tid, 0)
        if ver_val > prev:
            cnmt_map[base_tid] = ver_val
    print(f"[OK] Se obtuvieron {len(cnmt_map)} juegos con parches en nx-versions.")
    return cnmt_map


def load_manual_overrides():
    """Lee For PC/versiones_comerciales_manual.tsv si existe."""
    overrides = {}
    if not os.path.isfile(MANUAL_FILE):
        return overrides
    with open(MANUAL_FILE, "r", encoding="utf-8", errors="ignore") as f:
        for line in f:
            line = line.strip()
            if not line or line.startswith("#"):
                continue
            parts = line.split("|")
            if len(parts) < 2:
                continue
            base_tid = normalize_base_tid(parts[0])
            if not base_tid:
                continue
            ver = clean_field(parts[1]).lstrip("vV").strip()
            name = clean_field(parts[2]) if len(parts) >= 3 else ""
            if ver:
                overrides[base_tid] = (ver, name)
    print(f"[OK] Cargadas {len(overrides)} entradas manuales desde {os.path.basename(MANUAL_FILE)}.")
    return overrides


def detect_switch_sd():
    for letter in ("D", "E", "F", "G", "H"):
        pkg = f"{letter}:\\atmosphere\\package3"
        if os.path.isfile(pkg):
            return f"{letter}:"
    return None


def main():
    cnmt_map = {}
    try:
        cnmt_map = download_nx_versions()
    except Exception as exc:
        print(f"[WARN] No se pudo descargar nx-versions ({exc}). Se generara solo con catalogo local/manual.")

    manual_overrides = load_manual_overrides()

    # Fusionar todos los Title IDs
    all_tids = set(cnmt_map.keys()) | set(CURATED_COMMERCIAL_VERSIONS.keys()) | set(manual_overrides.keys())
    today = datetime.date.today().isoformat()

    rows = []
    commercial_count = 0
    for tid in sorted(all_tids):
        cnmt_ver = cnmt_map.get(tid, 0)
        comm_ver = ""
        name = ""

        if tid in CURATED_COMMERCIAL_VERSIONS:
            comm_ver, name = CURATED_COMMERCIAL_VERSIONS[tid]
        if tid in manual_overrides:
            m_ver, m_name = manual_overrides[tid]
            comm_ver = m_ver
            if m_name:
                name = m_name

        if comm_ver:
            commercial_count += 1
        elif cnmt_ver <= 0:
            continue

        rows.append(f"{tid}|{cnmt_ver}|{comm_ver}|{name}")

    os.makedirs(os.path.dirname(OUT_SD_ROOT), exist_ok=True)
    with open(OUT_SD_ROOT, "w", encoding="utf-8", newline="\n") as out:
        out.write("# StratosNX XCI Loader NX - Base local de versiones de juegos\n")
        out.write(f"# Actualizada: {today} | Total juegos: {len(rows)} | Con version comercial: {commercial_count}\n")
        out.write("# Formato: BaseTitleID|UltimaVersionCNMT|VersionComercial|Nombre\n")
        for r in rows:
            out.write(r + "\n")

    size_kb = os.path.getsize(OUT_SD_ROOT) / 1024.0
    src_hash = sha256_file(OUT_SD_ROOT)
    print(f"[OK] Generado: {OUT_SD_ROOT}")
    print(f"     {len(rows)} juegos ({commercial_count} con version comercial exacta), {size_kb:.1f} KB")
    print(f"     SHA256={src_hash}")

    sd = detect_switch_sd()
    if sd:
        sd_dst = os.path.join(sd + os.sep, "switch", "XCI Loader NX", "versions_db.tsv")
        os.makedirs(os.path.dirname(sd_dst), exist_ok=True)
        shutil.copy2(OUT_SD_ROOT, sd_dst)
        dst_hash = sha256_file(sd_dst)
        if dst_hash == src_hash:
            print(f"[SYNC] Copiado y verificado en microSD: {sd_dst}")
        else:
            print(f"[ERR] Fallo verificacion SHA-256 al copiar a {sd_dst}!", file=sys.stderr)
            return 1
    else:
        print("[INFO] MicroSD de Nintendo Switch no conectada; copia luego SD_card_root\\switch\\XCI Loader NX\\versions_db.tsv")
    return 0


if __name__ == "__main__":
    sys.exit(main())
