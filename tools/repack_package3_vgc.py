#!/usr/bin/env python3
"""
Empaqueta package3 limpio partiendo del package3 oficial de Atmosphere 1.12.3-master-48d32d177,
reemplazando unicamente los KIPs compilados (Loader, NCM, sm, ams_mitm) y recalculando TODOS los
encabezados FSS0 (0x40..), kip_meta (0x400..) y hashes SHA-256 con verificacion estricta.
"""
import hashlib
import os
import struct
import sys

TOOLS_DIR = os.path.dirname(os.path.abspath(__file__))
OFFICIAL_P3_CANDIDATES = [
    os.path.join(TOOLS_DIR, "official_base", "atmosphere-1.12.3-master-48d32d177", "package3"),
    r"C:\Users\exbinario\Downloads\atmosphere-1.12.3-master-48d32d177+hbl-2.4.5+hbmenu-3.6.1\atmosphere\package3",
]
OFFICIAL_P3 = next((p for p in OFFICIAL_P3_CANDIDATES if os.path.isfile(p)), OFFICIAL_P3_CANDIDATES[0])
AMS_ROOT = os.path.abspath(os.path.join(TOOLS_DIR, "..", "repoatmosphere"))
OUT_P3_REPO = os.path.abspath(os.path.join(TOOLS_DIR, "..", "SD_card_root", "atmosphere", "package3"))


def resolve_sd_package3_path() -> str | None:
    if len(sys.argv) >= 2 and sys.argv[1]:
        arg = sys.argv[1].rstrip("\\/")
        if len(arg) == 2 and arg[1] == ":":
            arg += "\\"
        return os.path.join(arg, "atmosphere", "package3")
    for drive in ("D:", "E:", "F:", "G:", "H:"):
        cand = os.path.join(drive + "\\", "atmosphere", "package3")
        if os.path.isfile(cand):
            return cand
    return None

# Orden exacto en build_package3.py (FSS0 indices 7..14 y kip_meta indices 0..7)
KIP_ORDER = [
    b"emummc",
    b"Loader",
    b"NCM",
    b"ProcessManager",
    b"sm",
    b"boot",
    b"spl",
    b"ams_mitm",
]

OVERRIDES = {
    b"Loader": os.path.join(AMS_ROOT, r"stratosphere\loader\out\nintendo_nx_arm64_armv8a\release\loader.kip"),
    b"NCM": os.path.join(AMS_ROOT, r"stratosphere\ncm\out\nintendo_nx_arm64_armv8a\release\ncm.kip"),
    b"sm": os.path.join(AMS_ROOT, r"stratosphere\sm\out\nintendo_nx_arm64_armv8a\release\sm.kip"),
    b"ams_mitm": os.path.join(AMS_ROOT, r"stratosphere\ams_mitm\out\nintendo_nx_arm64_armv8a\release\ams_mitm.kip"),
}


def main() -> int:
    with open(OFFICIAL_P3, "rb") as f:
        orig = f.read()

    if len(orig) != 0x800000 or orig[:4] != b"PK31" or orig[0x20:0x24] != b"FSS0":
        raise RuntimeError("package3 oficial invalido")

    num_contents = struct.unpack_from("<I", orig, 0x30)[0]
    if num_contents != 15:
        raise RuntimeError(f"Esperados 15 content headers en FSS0, encontrados {num_contents}")

    # 1. Leer los 8 KIPs originales desde FSS0[7..14]
    kips = {}
    for idx, expected_name in enumerate(KIP_ORDER):
        hdr_off = 0x40 + (7 + idx) * 0x20
        co, cs, ct, _f0, _f1, _f2, _rsv, raw_name = struct.unpack_from("<IIBBBBI16s", orig, hdr_off)
        name = raw_name.rstrip(b"\x00")
        if name != expected_name:
            raise RuntimeError(f"FSS0[{7+idx}] esperaba {expected_name!r}, encontro {name!r}")
        kips[name] = orig[co : co + cs]

    # 2. Aplicar overrides de KIPs recompilados
    for name, path in OVERRIDES.items():
        if not os.path.isfile(path):
            raise FileNotFoundError(f"No existe KIP compilado: {path}")
        data = open(path, "rb").read()
        if data[:4] != b"KIP1":
            raise RuntimeError(f"KIP invalido (magic != KIP1): {path}")
        old_pid = struct.unpack_from("<Q", kips[name], 0x10)[0]
        new_pid = struct.unpack_from("<Q", data, 0x10)[0]
        if old_pid != new_pid:
            raise RuntimeError(f"ProgramId distinto en {name!r}: orig=0x{old_pid:016X} nuevo=0x{new_pid:016X}")
        print(f"[OVERRIDE] {name.decode():15s} pid=0x{new_pid:016X} orig={len(kips[name]):7d} B -> nuevo={len(data):7d} B sha256={hashlib.sha256(data).hexdigest()}")
        kips[name] = data

    # 3. Reconstruir package3 conservando todo excepto encabezados de KIPs (FSS0[7..14], kip_meta[0..7]) y bloque 0x100000..0x400000
    buf = bytearray(orig)
    buf[0x100000:0x400000] = b"\xCC" * 0x300000

    ofs = 0x100000
    for idx, name in enumerate(KIP_ORDER):
        data = kips[name]
        if ofs + len(data) > 0x400000:
            raise RuntimeError(f"Desbordamiento del bloque KIP (3 MB) en {name!r}")

        buf[ofs : ofs + len(data)] = data

        # Actualizar FSS0 content header (manteniendo content_type original: 8 para emummc, 6 para KIP)
        hdr_off = 0x40 + (7 + idx) * 0x20
        ct = 8 if idx == 0 else 6
        struct.pack_into("<IIBBBBI16s", buf, hdr_off, ofs, len(data), ct, 0, 0, 0, 0xCCCCCCCC, name)

        # Actualizar kip_meta (0x400 + idx * 0x30): pid(8) + rel_ofs(4) + size(4) + sha256(32)
        meta_off = 0x400 + idx * 0x30
        pid_bytes = data[0x10:0x18]
        digest = hashlib.sha256(data).digest()
        buf[meta_off : meta_off + 8] = pid_bytes
        struct.pack_into("<II", buf, meta_off + 8, ofs - 0x100000, len(data))
        buf[meta_off + 16 : meta_off + 48] = digest

        ofs = (ofs + len(data) + 0xF) & ~0xF

    # 4. Verificacion estricta de los 8 KIPs incrustados
    print("\n=== VERIFICACION PACKAGE3 ===")
    for idx, name in enumerate(KIP_ORDER):
        hdr_off = 0x40 + (7 + idx) * 0x20
        co, cs, ct = struct.unpack_from("<IIB", buf, hdr_off)
        meta_off = 0x400 + idx * 0x30
        mpid, mrel, msz = struct.unpack_from("<QII", buf, meta_off)
        mhash = bytes(buf[meta_off + 16 : meta_off + 48])
        embedded = bytes(buf[co : co + cs])
        calc = hashlib.sha256(embedded).digest()
        assert co == 0x100000 + mrel, f"Offset mismatch en {name}"
        assert cs == msz, f"Size mismatch en {name}"
        assert mhash == calc, f"SHA-256 mismatch en {name}"
        assert embedded[:4] == b"KIP1", f"Magic KIP1 invalido en {name}"
        print(f"  OK [{idx}] {name.decode():15s} pid=0x{mpid:016X} off=0x{co:06X} size=0x{cs:05X} ({cs:6d} B) sha256={calc.hex()[:16]}...")

    os.makedirs(os.path.dirname(OUT_P3_REPO), exist_ok=True)
    with open(OUT_P3_REPO, "wb") as f:
        f.write(buf)
    p3_sha = hashlib.sha256(buf).hexdigest()
    print(f"\n[OK] Escrito: {OUT_P3_REPO} ({len(buf)} B) SHA-256={p3_sha}")

    out_p3_sd = resolve_sd_package3_path()
    if out_p3_sd and os.path.isdir(os.path.dirname(out_p3_sd)):
        with open(out_p3_sd, "wb") as f:
            f.write(buf)
        print(f"[OK] Sincronizado en microSD: {out_p3_sd}")
    else:
        print(f"[INFO] MicroSD con atmosphere\\package3 no detectada; sincronizar manualmente luego.")

    # Eliminar cualquier KIP suelto obsoleto en atmosphere/kips/ que sobreescribiria a package3 en fusee.bin
    check_dirs = [os.path.dirname(OUT_P3_REPO)]
    if out_p3_sd:
        check_dirs.append(os.path.dirname(out_p3_sd))
    for root_dir in check_dirs:
        kips_dir = os.path.join(root_dir, "kips")
        if os.path.isdir(kips_dir):
            for stale_name in ("ams_mitm.kip", "ncm.kip", "sm.kip", "loader.kip"):
                stale_path = os.path.join(kips_dir, stale_name)
                if os.path.isfile(stale_path):
                    os.remove(stale_path)
                    print(f"[CLEAN] Eliminado override KIP obsoleto: {stale_path}")

    return 0


if __name__ == "__main__":
    sys.exit(main())
