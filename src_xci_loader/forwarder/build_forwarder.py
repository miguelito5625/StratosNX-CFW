#!/usr/bin/env python3
"""
build_forwarder.py — Compila el forwarder HOS 23.0.1 de XCI Loader NX,
empaqueta sus 3 NCAs (Program, Control, Meta) con cifrado de cabecera NCA3
estandar (AES-128-XTS con header_key retail), los valida con hactool y genera
los archivos embebibles C (vgc_v2_forwarder_blob.h/.c) para auto-instalacion
al inicio de la app (estilo Tinfoil).
"""
import hashlib
import os
import shutil
import struct
import subprocess
import sys
from pathlib import Path
from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes

REPO_ROOT = Path(__file__).resolve().parents[2]
FWD_DIR   = REPO_ROOT / "src_xci_loader" / "forwarder"
BUILD_DIR = REPO_ROOT / "src_xci_loader" / "build" / "forwarder"
APP_V2    = REPO_ROOT / "src_xci_loader" / "app_v2"
KEYS_PATH = REPO_ROOT / "NSCB_XCI_Merger" / "keys" / "prod.keys"
ICON_PATH = APP_V2 / "icon_v2.jpg"

FORWARDER_TID     = 0x055843494C440000
FORWARDER_NAME    = "XCI Loader NX"
FORWARDER_AUTHOR  = "StratosNX CFW Team"
FORWARDER_VERSION = "2.1.0"
TARGET_NRO_PATH   = "sdmc:/switch/XCI Loader NX/XCI Loader NX.nro"
TARGET_NRO_ARGV   = '"sdmc:/switch/XCI Loader NX/XCI Loader NX.nro"'

DEVKIT_BIN = [
    r"C:\devkitPro\devkitA64\bin",
    r"C:\devkitPro\tools\bin",
    r"C:\devkitPro\msys2\usr\bin",
]

IVFC_BLOCK_SIZE       = 0x4000
PFS0_EXEFS_BLOCK_SIZE = 0x10000
PFS0_META_BLOCK_SIZE  = 0x1000
PFS0_PADDING_SIZE     = 0x200
NCA_SECTOR_SIZE       = 0x200
NCA3_MAGIC            = 0x3341434E


def tool_env():
    env = os.environ.copy()
    env["DEVKITPRO"] = "C:/devkitPro"
    env["PATH"] = ";".join(DEVKIT_BIN) + ";" + env.get("PATH", "")
    return env


def run(cmd, env=None):
    exe = shutil.which(str(cmd[0]), path=env["PATH"] if env else None) or str(cmd[0])
    full_cmd = [exe] + [str(x) for x in cmd[1:]]
    print("[CMD]", " ".join(full_cmd))
    res = subprocess.run(full_cmd, env=env, capture_output=True, text=True)
    if res.returncode != 0:
        print(res.stdout)
        print(res.stderr, file=sys.stderr)
        raise RuntimeError(f"Command failed ({res.returncode}): {cmd[0]}")
    return res.stdout + res.stderr


def load_header_key(keys_path: Path) -> bytes:
    with open(keys_path, "r", encoding="utf-8", errors="ignore") as f:
        for line in f:
            line = line.strip()
            if not line or line.startswith("#") or "=" not in line:
                continue
            k, v = line.split("=", 1)
            if k.strip() == "header_key":
                key = bytes.fromhex(v.strip())
                if len(key) != 32:
                    raise ValueError(f"header_key length invalid: {len(key)}")
                return key
    raise FileNotFoundError(f"header_key not found in {keys_path}")


def gf128_mul_alpha(tweak: bytearray):
    carry = 0
    for i in range(16):
        b = tweak[i]
        tweak[i] = ((b << 1) & 0xFF) | carry
        carry = (b >> 7) & 1
    if carry:
        tweak[0] ^= 0x87


def aes_xts_encrypt_nintendo(data: bytes, key: bytes, start_sector: int = 0) -> bytes:
    """Nintendo Switch AES-128-XTS (big-endian sector number tweak)."""
    assert len(key) == 32
    assert len(data) % 0x200 == 0
    k1, k2 = key[:16], key[16:]
    enc_data = Cipher(algorithms.AES(k1), modes.ECB()).encryptor()
    enc_tweak = Cipher(algorithms.AES(k2), modes.ECB()).encryptor()

    out = bytearray(len(data))
    num_sectors = len(data) // 0x200
    for s in range(num_sectors):
        sec_idx = start_sector + s
        # Nintendo XTS tweak: 16-byte big-endian sector number (0..7 zeros, 8..15 BE u64)
        tweak_in = struct.pack(">QQ", 0, sec_idx)
        tweak = bytearray(enc_tweak.update(tweak_in))
        sec_off = s * 0x200
        for blk in range(0, 0x200, 16):
            p = data[sec_off + blk : sec_off + blk + 16]
            xored = bytes(p[i] ^ tweak[i] for i in range(16))
            c = enc_data.update(xored)
            out[sec_off + blk : sec_off + blk + 16] = bytes(c[i] ^ tweak[i] for i in range(16))
            gf128_mul_alpha(tweak)
    return bytes(out)


def align_up(val: int, align: int) -> int:
    return (val + align - 1) & ~(align - 1)


def pad_to_block(data: bytes, block: int) -> bytes:
    rem = len(data) % block
    if rem == 0:
        # Match sphaira/owo write_padding behavior when non-zero; exact block multiple needs 0 or block
        return data
    return data + b"\x00" * (block - rem)


def build_pfs0(entries: list[tuple[str, bytes]]) -> bytes:
    str_table = bytearray()
    file_table = bytearray()
    data_off = 0
    for name, content in entries:
        name_off = len(str_table)
        str_table.extend(name.encode("utf-8") + b"\x00")
        file_table.extend(struct.pack("<QQII", data_off, len(content), name_off, 0))
        data_off += len(content)
    # Align string table to 0x20
    pad_len = align_up(len(str_table), 0x20) - len(str_table)
    str_table.extend(b"\x00" * pad_len)
    header = struct.pack("<4sIII", b"PFS0", len(entries), len(str_table), 0)
    out = bytearray()
    out.extend(header)
    out.extend(file_table)
    out.extend(str_table)
    for _, content in entries:
        out.extend(content)
    return bytes(out)


def build_pfs0_hash_table(pfs0: bytes, block_size: int) -> bytes:
    out = bytearray()
    for off in range(0, len(pfs0), block_size):
        out.extend(hashlib.sha256(pfs0[off : off + block_size]).digest())
    return bytes(out)


def build_romfs_using_tool(files: list[tuple[str, bytes]], work_dir: Path, env: dict) -> bytes:
    """Use devkitPro's official build_romfs.exe for 100% compliant RomFS layout."""
    if work_dir.exists():
        import shutil
        shutil.rmtree(work_dir)
    work_dir.mkdir(parents=True, exist_ok=True)
    for rel_name, content in files:
        p = work_dir / rel_name.lstrip("/")
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_bytes(content)
    out_romfs = work_dir.with_suffix(".romfs")
    run(["build_romfs", str(work_dir), str(out_romfs)], env=env)
    return out_romfs.read_bytes()


def ivfc_create_level(src: bytes) -> bytes:
    out = bytearray()
    for off in range(0, len(src), IVFC_BLOCK_SIZE):
        out.extend(hashlib.sha256(src[off : off + IVFC_BLOCK_SIZE]).digest())
    return pad_to_block(bytes(out), IVFC_BLOCK_SIZE)


def make_pfs0_section(entries: list[tuple[str, bytes]], block_size: int) -> tuple[bytes, bytes]:
    """Returns (section_bytes_aligned_0x200, fs_header_0x200)."""
    pfs0 = build_pfs0(entries)
    ht = build_pfs0_hash_table(pfs0, block_size)
    master_hash = hashlib.sha256(ht).digest()

    ht_padded = pad_to_block(ht, PFS0_PADDING_SIZE)
    if len(ht_padded) == len(ht):
        # Always have at least 0x200 aligned start for PFS0
        pass
    pfs0_off = len(ht_padded)

    sec = bytearray()
    sec.extend(ht_padded)
    sec.extend(pfs0)
    sec = bytearray(pad_to_block(bytes(sec), NCA_SECTOR_SIZE))

    # Build 0x200 FsHeader (exact nca.hpp layout)
    fs_hdr = bytearray(0x200)
    # version=2, fs_type=1(PFS0), hash_type=2(HierarchicalSha256), enc_type=1(None)
    struct.pack_into("<HBBBB", fs_hdr, 0x00, 2, 1, 2, 1, 0)
    # HierarchicalSha256Data at offset 0x08 (0xF8 bytes):
    # master_hash[0x20] @ 0x08, block_size @ 0x28, layer_count=2 @ 0x2C
    # hash_layer (off=0, size=len(ht)) @ 0x30
    # pfs0_layer (off=pfs0_off, size=len(pfs0)) @ 0x40
    fs_hdr[0x08 : 0x28] = master_hash
    struct.pack_into("<II", fs_hdr, 0x28, block_size, 2)
    struct.pack_into("<QQ", fs_hdr, 0x30, 0, len(ht))
    struct.pack_into("<QQ", fs_hdr, 0x40, pfs0_off, len(pfs0))

    return bytes(sec), bytes(fs_hdr)


def make_romfs_section(romfs_raw: bytes) -> tuple[bytes, bytes]:
    """Returns (section_bytes_aligned_0x200, fs_header_0x200)."""
    romfs_data_size = len(romfs_raw)
    levels = [b""] * 6
    levels[5] = pad_to_block(romfs_raw, IVFC_BLOCK_SIZE)
    level_sizes = [0] * 6
    level_sizes[5] = romfs_data_size

    for b in range(4, -1, -1):
        levels[b] = ivfc_create_level(levels[b + 1])
        level_sizes[b] = len(levels[b])

    logical_offsets = [0] * 6
    for i in range(1, 6):
        logical_offsets[i] = logical_offsets[i - 1] + len(levels[i - 1])

    master_hash = hashlib.sha256(levels[0]).digest()

    sec = bytearray()
    for lv in levels:
        sec.extend(lv)
    sec = bytearray(pad_to_block(bytes(sec), NCA_SECTOR_SIZE))

    # Build 0x200 FsHeader
    fs_hdr = bytearray(0x200)
    # version=2, fs_type=0(RomFS), hash_type=3(HierarchicalIntegrity), enc_type=1(None)
    struct.pack_into("<HBBBB", fs_hdr, 0x00, 2, 0, 3, 1, 0)
    # IntegrityMetaInfo at 0x08:
    # magic='IVFC'(0x43465649), version=0x20000, master_hash_size=0x20, max_layers=7
    struct.pack_into("<4sIII", fs_hdr, 0x08, b"IVFC", 0x20000, 0x20, 7)
    # 6 levels starting at 0x18 (each 0x18 bytes: u64 logical_off, u64 hash_data_size, u32 block_size_log2=0x0E, u32 reserved)
    for i in range(6):
        struct.pack_into("<QQII", fs_hdr, 0x18 + i * 0x18, logical_offsets[i], level_sizes[i], 0x0E, 0)
    # signature_salt[0x20] at 0xA8 (zeros)
    # master_hash[0x20] at 0xC8
    fs_hdr[0xC8 : 0xE8] = master_hash

    return bytes(sec), bytes(fs_hdr)


def build_nca(tid: int, content_type: int, sections: list[tuple[int, bytes, bytes]], header_key: bytes) -> bytes:
    """
    sections: list of (section_index, section_bytes, fs_header_0x200)
    """
    hdr = bytearray(0xC00)
    body = bytearray()
    cur_off = 0xC00

    for idx, sec_bytes, fs_hdr in sections:
        assert len(sec_bytes) % NCA_SECTOR_SIZE == 0
        assert len(fs_hdr) == 0x200
        start_off = cur_off
        end_off = cur_off + len(sec_bytes)
        body.extend(sec_bytes)
        cur_off = end_off

        # SectionTableEntry at 0x240 + idx*0x10
        struct.pack_into("<IIBBHI", hdr, 0x240 + idx * 0x10,
                         start_off // NCA_SECTOR_SIZE,
                         end_off // NCA_SECTOR_SIZE,
                         1, 0, 0, 0)
        # FsHeader at 0x400 + idx*0x200
        hdr[0x400 + idx * 0x200 : 0x400 + (idx + 1) * 0x200] = fs_hdr
        # FsHeader hash at 0x280 + idx*0x20
        hdr[0x280 + idx * 0x20 : 0x280 + (idx + 1) * 0x20] = hashlib.sha256(fs_hdr).digest()

    total_size = 0xC00 + len(body)
    # Common header fields at 0x200:
    # magic('NCA3'), dist_type=0(Download/System), content_type, old_key_gen=0, kaek_index=0
    struct.pack_into("<IBBBB", hdr, 0x200, NCA3_MAGIC, 0, content_type, 0, 0)
    struct.pack_into("<QQII", hdr, 0x208, total_size, tid, 0, 0x000C1100)

    enc_hdr = aes_xts_encrypt_nintendo(bytes(hdr), header_key, start_sector=0)
    return enc_hdr + bytes(body)


def patch_npdm_force_debug(npdm_bytes: bytes) -> bytes:
    """
    Verify/enforce Atmosphere 1.8.0+ / HOS 19.0+ ForceDebug bit (BIT(19)) in KAC MiscFlags
    for both ACI0 and ACID, matching sphaira/owo.cpp.
    """
    buf = bytearray(npdm_bytes)
    aci0_off = struct.unpack_from("<I", buf, 0x70)[0]
    acid_off = struct.unpack_from("<I", buf, 0x78)[0]

    aci0_kac_off, aci0_kac_sz = struct.unpack_from("<II", buf, aci0_off + 0x30)
    acid_kac_off, acid_kac_sz = struct.unpack_from("<II", buf, acid_off + 0x230)

    def patch_kac(off, sz):
        pattern = (1 << 16) - 1  # 0xFFFF
        mask = (1 << 16) | pattern  # 0x1FFFF
        for i in range(0, sz, 4):
            val = struct.unpack_from("<I", buf, off + i)[0]
            if (val & mask) == pattern:
                # Set ForceDebug (bit 19) = (1 << 19) | pattern
                new_val = (1 << 19) | pattern
                struct.pack_into("<I", buf, off + i, new_val)
                return True
        return False

    ok1 = patch_kac(aci0_off + aci0_kac_off, aci0_kac_sz)
    ok2 = patch_kac(acid_off + acid_kac_off, acid_kac_sz)
    print(f"[NPDM] KAC MiscFlags ForceDebug patch: aci0={ok1}, acid={ok2}")
    return bytes(buf)


def build_control_nacp(env: dict) -> bytes:
    """Create a 16 KB control.nacp matching Tinfoil/Sphaira forwarder fields."""
    nacp_tmp = BUILD_DIR / "control.nacp"
    run([
        "nacptool", "--create",
        FORWARDER_NAME, FORWARDER_AUTHOR, FORWARDER_VERSION,
        str(nacp_tmp),
        f"--titleid={FORWARDER_TID:016x}"
    ], env=env)
    buf = bytearray(nacp_tmp.read_bytes())
    assert len(buf) == 0x4000

    # Fill all 16 language title/author entries so every Switch language displays cleanly
    name_b = FORWARDER_NAME.encode("utf-8")[:0x1FF]
    auth_b = FORWARDER_AUTHOR.encode("utf-8")[:0xFF]
    for i in range(16):
        base = i * 0x300
        buf[base : base + 0x200] = name_b + b"\x00" * (0x200 - len(name_b))
        buf[base + 0x200 : base + 0x300] = auth_b + b"\x00" * (0x100 - len(auth_b))

    # Misc NACP settings matching Tinfoil & Sphaira (no profile picker, no save data, no video capture RAM penalty)
    buf[0x3025] = 0x00  # startup_user_account = None (launch straight in, like Tinfoil)
    buf[0x3026] = 0x00  # user_account_switch_lock = Allow
    buf[0x3027] = 0x01  # add_on_content_registration_type = OnDemand
    struct.pack_into("<I", buf, 0x302C, 0x00000BFF)  # supported_language_flag (matches Tinfoil)
    buf[0x3034] = 0x00  # screenshot = Allow
    buf[0x3035] = 0x00  # video_capture = Disabled (maximizes free RAM for XCI Loader NX)
    buf[0x3036] = 0x00  # data_loss_confirmation = None
    buf[0x3037] = 0x00  # play_log_policy = Open
    struct.pack_into("<Q", buf, 0x3038, FORWARDER_TID)  # presence_group_id
    # display_version at 0x3060 (0x10 bytes)
    ver_b = FORWARDER_VERSION.encode("utf-8")[:0x0F]
    buf[0x3060 : 0x3070] = ver_b + b"\x00" * (0x10 - len(ver_b))
    struct.pack_into("<Q", buf, 0x3070, FORWARDER_TID ^ 0x1000)  # add_on_content_base_id
    struct.pack_into("<Q", buf, 0x3078, FORWARDER_TID)  # save_data_owner_id
    # Disable save data creation (0 bytes)
    for off in (0x3080, 0x3088, 0x3090, 0x3098, 0x3148, 0x3150, 0x3158, 0x3160):
        struct.pack_into("<Q", buf, off, 0)
    buf[0x30F0] = 0x02  # logo_type = Nintendo
    buf[0x30F1] = 0x00  # logo_handling = Auto
    buf[0x30F4] = 0x00  # required_network_service_license_on_launch = None
    # local_communication_id[8] at 0x30B0
    for i in range(8):
        struct.pack_into("<Q", buf, 0x30B0 + i * 8, FORWARDER_TID)
    struct.pack_into("<Q", buf, 0x3100, FORWARDER_TID)  # pseudo_device_id_seed
    buf[0x3210] = 0x00  # play_log_query_capability = None

    nacp_tmp.write_bytes(bytes(buf))
    return bytes(buf)


def build_cnmt(tid: int, prog_nca: bytes, ctrl_nca: bytes) -> tuple[bytes, bytes, bytes]:
    """
    Build Application_<TID>.cnmt (raw bytes) and return (cnmt_bytes, prog_hash, ctrl_hash).
    """
    prog_hash = hashlib.sha256(prog_nca).digest()
    ctrl_hash = hashlib.sha256(ctrl_nca).digest()

    # CnmtHeader (0x20 bytes):
    # u64 tid, u32 title_version(0), u8 meta_type(0x80=Application), u8 platform(0),
    # NcmContentMetaHeader (u16 ext_hdr_sz=0x10, u16 content_cnt=2, u16 content_meta_cnt=0, u8 attrs=0, u8 storage_id=0),
    # u8 install_type(0), u8 pad(0), u32 req_sys_ver(0), u8 pad[4]
    cnmt_hdr = struct.pack(
        "<QIBBHHHBBBBII",
        tid, 0, 0x80, 0,
        0x10, 2, 0, 0, 0,
        0, 0, 0, 0
    )
    assert len(cnmt_hdr) == 0x20

    # NcmApplicationMetaExtendedHeader (0x10 bytes): patch_id, req_sys_ver, req_app_ver
    ext_hdr = struct.pack("<QII", tid | 0x800, 0, 0)
    assert len(ext_hdr) == 0x10

    def pack_content_info(h: bytes, size: int, ctype: int) -> bytes:
        # NcmPackagedContentInfo (0x38 bytes): hash[0x20] + NcmContentInfo(0x18)
        # NcmContentInfo: content_id[0x10], size_low(u32), size_high(u8), attr(u8), content_type(u8), id_offset(u8)
        return h + h[:16] + struct.pack("<IBBBB", size & 0xFFFFFFFF, (size >> 32) & 0xFF, 0, ctype, 0)

    pci_prog = pack_content_info(prog_hash, len(prog_nca), 1)  # NcmContentType_Program = 1
    pci_ctrl = pack_content_info(ctrl_hash, len(ctrl_nca), 3)  # NcmContentType_Control = 3
    digest = b"\x00" * 0x20

    cnmt_bytes = cnmt_hdr + ext_hdr + pci_prog + pci_ctrl + digest
    return cnmt_bytes, prog_hash, ctrl_hash


def emit_c_blob(prog_nca: bytes, prog_hash: bytes,
                ctrl_nca: bytes, ctrl_hash: bytes,
                meta_nca: bytes, meta_hash: bytes):
    hdr_path = APP_V2 / "vgc_v2_forwarder_blob.h"
    src_path = APP_V2 / "vgc_v2_forwarder_blob.c"

    hdr_content = f"""/*
 * Auto-generado por src_xci_loader/forwarder/build_forwarder.py — NO EDITAR A MANO.
 * Contiene los 3 NCAs pre-empaquetados y validados del forwarder Home Screen de XCI Loader NX.
 */
#ifndef VGC_V2_FORWARDER_BLOB_H
#define VGC_V2_FORWARDER_BLOB_H

#include <stdint.h>
#include <stddef.h>

#define VGC_FWD_TITLE_ID       0x{FORWARDER_TID:016X}ULL
#define VGC_FWD_PATCH_ID       0x{FORWARDER_TID | 0x800:016X}ULL
#define VGC_FWD_VERSION        0U

extern const uint8_t g_vgc_fwd_prog_nca[];
extern const size_t  g_vgc_fwd_prog_nca_size;
extern const uint8_t g_vgc_fwd_prog_id[16];

extern const uint8_t g_vgc_fwd_ctrl_nca[];
extern const size_t  g_vgc_fwd_ctrl_nca_size;
extern const uint8_t g_vgc_fwd_ctrl_id[16];

extern const uint8_t g_vgc_fwd_meta_nca[];
extern const size_t  g_vgc_fwd_meta_nca_size;
extern const uint8_t g_vgc_fwd_meta_id[16];

#endif /* VGC_V2_FORWARDER_BLOB_H */
"""
    hdr_path.write_text(hdr_content, encoding="utf-8")

    def fmt_arr(name: str, data: bytes) -> str:
        lines = [f"const uint8_t {name}[] = {{"]
        for i in range(0, len(data), 16):
            chunk = data[i : i + 16]
            lines.append("    " + ", ".join(f"0x{b:02X}" for b in chunk) + ",")
        lines.append("};")
        return "\n".join(lines)

    src_parts = [
        '/* Auto-generado por src_xci_loader/forwarder/build_forwarder.py — NO EDITAR A MANO. */',
        '#include "vgc_v2_forwarder_blob.h"',
        "",
        fmt_arr("g_vgc_fwd_prog_nca", prog_nca),
        f"const size_t g_vgc_fwd_prog_nca_size = {len(prog_nca)}U;",
        fmt_arr("g_vgc_fwd_prog_id", prog_hash[:16]),
        "",
        fmt_arr("g_vgc_fwd_ctrl_nca", ctrl_nca),
        f"const size_t g_vgc_fwd_ctrl_nca_size = {len(ctrl_nca)}U;",
        fmt_arr("g_vgc_fwd_ctrl_id", ctrl_hash[:16]),
        "",
        fmt_arr("g_vgc_fwd_meta_nca", meta_nca),
        f"const size_t g_vgc_fwd_meta_nca_size = {len(meta_nca)}U;",
        fmt_arr("g_vgc_fwd_meta_id", meta_hash[:16]),
        "",
    ]
    src_path.write_text("\n".join(src_parts), encoding="utf-8")
    total_kb = (len(prog_nca) + len(ctrl_nca) + len(meta_nca)) / 1024.0
    print(f"[BLOB] Generated {hdr_path.name} + {src_path.name} (total NCAs: {total_kb:.1f} KB)")


def main():
    BUILD_DIR.mkdir(parents=True, exist_ok=True)
    env = tool_env()
    header_key = load_header_key(KEYS_PATH)

    # 1. Compile forwarder NSO (based on nx-hbloader v2.4.5)
    cflags = [
        "-march=armv8-a", "-mtune=cortex-a57", "-mtp=soft", "-fPIE",
        "-O2", "-ffunction-sections", "-Wall", "-Wextra",
        "-D__SWITCH__", '-DVERSION="v2.4.5-stratosnx"',
        "-IC:/devkitPro/libnx/include",
    ]
    run(["aarch64-none-elf-gcc", *cflags, "-c", str(FWD_DIR / "main.c"), "-o", str(BUILD_DIR / "main.o")], env=env)
    run(["aarch64-none-elf-gcc", "-march=armv8-a", "-mtune=cortex-a57", "-mtp=soft", "-fPIE",
         "-c", str(FWD_DIR / "trampoline.s"), "-o", str(BUILD_DIR / "trampoline.o")], env=env)
    run([
        "aarch64-none-elf-gcc",
        "-specs=C:/devkitPro/libnx/switch.specs",
        "-march=armv8-a", "-mtune=cortex-a57", "-mtp=soft", "-fPIE",
        "-Wl,-wrap,exit",
        "-LC:/devkitPro/libnx/lib",
        str(BUILD_DIR / "main.o"), str(BUILD_DIR / "trampoline.o"),
        "-lnx", "-o", str(BUILD_DIR / "forwarder.elf")
    ], env=env)
    run(["elf2nso", str(BUILD_DIR / "forwarder.elf"), str(BUILD_DIR / "main")], env=env)
    run(["npdmtool", str(FWD_DIR / "forwarder.json"), str(BUILD_DIR / "main.npdm")], env=env)

    main_nso  = (BUILD_DIR / "main").read_bytes()
    main_npdm = patch_npdm_force_debug((BUILD_DIR / "main.npdm").read_bytes())
    (BUILD_DIR / "main.npdm").write_bytes(main_npdm)

    # Verify NPDM with hactool
    npdm_info = run(["hactool", "-t", "npdm", str(BUILD_DIR / "main.npdm")], env=env)
    for line in npdm_info.splitlines():
        if any(k in line for k in ("Title Name", "Title ID", "Application Type", "Force Debug", "MMU Flags", "Pool Partition")):
            print("[NPDM]", line.strip())

    # 2. Build Program NCA (Section 0 = ExeFS, Section 1 = RomFS)
    exefs_sec, exefs_hdr = make_pfs0_section([("main", main_nso), ("main.npdm", main_npdm)], PFS0_EXEFS_BLOCK_SIZE)
    prog_romfs_raw = build_romfs_using_tool([
        ("nextNroPath", TARGET_NRO_PATH.encode("utf-8")),
        ("nextArgv", TARGET_NRO_ARGV.encode("utf-8")),
    ], BUILD_DIR / "prog_romfs_dir", env)
    prog_romfs_sec, prog_romfs_hdr = make_romfs_section(prog_romfs_raw)
    prog_nca = build_nca(
        FORWARDER_TID, 0,  # ContentType_Program = 0
        [(0, exefs_sec, exefs_hdr), (1, prog_romfs_sec, prog_romfs_hdr)],
        header_key
    )

    # 3. Build Control NCA (Section 0 = RomFS with control.nacp + icon_AmericanEnglish.dat)
    control_nacp = build_control_nacp(env)
    icon_bytes = ICON_PATH.read_bytes()
    ctrl_romfs_raw = build_romfs_using_tool([
        ("control.nacp", control_nacp),
        ("icon_AmericanEnglish.dat", icon_bytes),
    ], BUILD_DIR / "ctrl_romfs_dir", env)
    ctrl_romfs_sec, ctrl_romfs_hdr = make_romfs_section(ctrl_romfs_raw)
    ctrl_nca = build_nca(
        FORWARDER_TID, 2,  # ContentType_Control = 2
        [(0, ctrl_romfs_sec, ctrl_romfs_hdr)],
        header_key
    )

    # 4. Build Meta NCA (Section 0 = PFS0 with Application_<TID>.cnmt)
    cnmt_bytes, prog_hash, ctrl_hash = build_cnmt(FORWARDER_TID, prog_nca, ctrl_nca)
    cnmt_name = f"Application_{FORWARDER_TID:016x}.cnmt"
    meta_sec, meta_hdr = make_pfs0_section([(cnmt_name, cnmt_bytes)], PFS0_META_BLOCK_SIZE)
    meta_nca = build_nca(
        FORWARDER_TID, 1,  # ContentType_Meta = 1
        [(0, meta_sec, meta_hdr)],
        header_key
    )
    meta_hash = hashlib.sha256(meta_nca).digest()

    # Save individual NCAs and test NSP for hactool verification
    prog_name = f"{prog_hash[:16].hex()}.nca"
    ctrl_name = f"{ctrl_hash[:16].hex()}.nca"
    meta_name = f"{meta_hash[:16].hex()}.cnmt.nca"

    (BUILD_DIR / prog_name).write_bytes(prog_nca)
    (BUILD_DIR / ctrl_name).write_bytes(ctrl_nca)
    (BUILD_DIR / meta_name).write_bytes(meta_nca)

    nsp_bytes = build_pfs0([(meta_name, meta_nca), (prog_name, prog_nca), (ctrl_name, ctrl_nca)])
    nsp_path = BUILD_DIR / "XCI_Loader_NX_Forwarder.nsp"
    nsp_path.write_bytes(nsp_bytes)

    print(f"[NCA] Program: {prog_name} ({len(prog_nca)} B)")
    print(f"[NCA] Control: {ctrl_name} ({len(ctrl_nca)} B)")
    print(f"[NCA] Meta:    {meta_name} ({len(meta_nca)} B)")
    print(f"[NSP] Test NSP: {nsp_path} ({len(nsp_bytes)} B)")

    # 5. Strict hactool verification of ALL 3 NCAs (hashes, headers, extraction!)
    verify_dir = BUILD_DIR / "verify"
    verify_dir.mkdir(parents=True, exist_ok=True)
    for label, nca_file, extra in [
        ("Program", BUILD_DIR / prog_name, ["--exefsdir", str(verify_dir / "exefs"), "--romfsdir", str(verify_dir / "prog_romfs")]),
        ("Control", BUILD_DIR / ctrl_name, ["--romfsdir", str(verify_dir / "ctrl_romfs")]),
        ("Meta",    BUILD_DIR / meta_name, ["--section0dir", str(verify_dir / "meta_sec0")]),
    ]:
        out = run(["hactool", "-y", "-t", "nca", "-k", str(KEYS_PATH), *extra, str(nca_file)], env=env)
        bad_lines = []
        for line in out.splitlines():
            if "(FAIL)" in line:
                # Unsigned homebrew NCAs intentionally have zero RSA-2048 signatures
                if any(s in line for s in ("Fixed-Key Signature (FAIL)", "NPDM Signature (FAIL)", "Signature (FAIL)")):
                    continue
                bad_lines.append(line)
            if "Error:" in line or "Invalid NCA" in line:
                bad_lines.append(line)
        if bad_lines:
            print("\n".join(bad_lines))
            raise RuntimeError(f"hactool verification FAILED for {label} NCA!")
        good_count = out.count("(GOOD)")
        print(f"[VERIFY] {label} NCA hactool -y PASSED ({good_count} GOOD hashes, 0 hash/section errors)")

    # Verify extracted contents match byte-for-byte
    assert (verify_dir / "exefs" / "main").read_bytes() == main_nso
    assert (verify_dir / "exefs" / "main.npdm").read_bytes() == main_npdm
    assert (verify_dir / "prog_romfs" / "nextNroPath").read_bytes().decode("utf-8") == TARGET_NRO_PATH
    assert (verify_dir / "ctrl_romfs" / "control.nacp").read_bytes() == control_nacp
    assert (verify_dir / "ctrl_romfs" / "icon_AmericanEnglish.dat").read_bytes() == icon_bytes
    assert (verify_dir / "meta_sec0" / cnmt_name).read_bytes() == cnmt_bytes
    print("[VERIFY] All extracted ExeFS/RomFS/Control/CNMT files match 100% byte-for-byte!")

    # 6. Emit C blob files for embedding into XCI Loader NX.nro
    emit_c_blob(prog_nca, prog_hash, ctrl_nca, ctrl_hash, meta_nca, meta_hash)


if __name__ == "__main__":
    main()
