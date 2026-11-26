#!/usr/bin/env python3
"""
Servidor receptor de logs en tiempo real para StarDust CFW Pack - XCI Loader (VGC).
Escucha en UDP y TCP (puerto 5620 por defecto) en todas las interfaces (0.0.0.0)
y guarda todo lo recibido desde la Nintendo Switch en logs_live/switch_vgc_live.log
con vaciado inmediato a disco.
"""

import argparse
import datetime
import os
import socket
import sys
import threading

DEFAULT_HOST = "0.0.0.0"
DEFAULT_PORT = 5620

ROOT_DIR = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
LOG_DIR = os.path.join(ROOT_DIR, "logs_live")
LOG_FILE = os.path.join(LOG_DIR, "switch_vgc_live.log")

write_lock = threading.Lock()


def record_chunk(proto: str, addr, payload: bytes) -> None:
    text = payload.decode("utf-8", errors="replace")
    now = datetime.datetime.now().strftime("%Y-%m-%d %H:%M:%S.%f")[:-3]
    src = f"{addr[0]}:{addr[1]}"

    lines = text.splitlines()
    if not lines and text:
        lines = [text]

    with write_lock:
        os.makedirs(LOG_DIR, exist_ok=True)
        with open(LOG_FILE, "a", encoding="utf-8") as f:
            for line in lines:
                formatted = f"[{now}][{proto}][{src}] {line}\n"
                f.write(formatted)
                sys.stdout.write(formatted)
            f.flush()
        sys.stdout.flush()


def udp_worker(host: str, port: int) -> None:
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    sock.bind((host, port))
    while True:
        data, addr = sock.recvfrom(65535)
        if data:
            record_chunk("UDP", addr, data)


def tcp_client_worker(conn: socket.socket, addr) -> None:
    try:
        while True:
            data = conn.recv(4096)
            if not data:
                break
            record_chunk("TCP", addr, data)
    finally:
        conn.close()


def tcp_worker(host: str, port: int) -> None:
    sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    sock.bind((host, port))
    sock.listen(8)
    while True:
        conn, addr = sock.accept()
        t = threading.Thread(target=tcp_client_worker, args=(conn, addr), daemon=True)
        t.start()


def main() -> int:
    parser = argparse.ArgumentParser(description="Receptor de logs VGC en tiempo real desde Nintendo Switch")
    parser.add_argument("--host", default=DEFAULT_HOST)
    parser.add_argument("--port", type=int, default=DEFAULT_PORT)
    args = parser.parse_args()

    os.makedirs(LOG_DIR, exist_ok=True)
    now = datetime.datetime.now().strftime("%Y-%m-%d %H:%M:%S")
    banner = (
        f"========================================================================\n"
        f"[{now}] VGC LIVE LOG SERVER INICIADO en {args.host}:{args.port} (UDP + TCP)\n"
        f"Archivo destino: {LOG_FILE}\n"
        f"Esperando conexion Wi-Fi de Nintendo Switch (192.168.1.0/24 -> 192.168.1.18:{args.port})...\n"
        f"========================================================================\n"
    )
    with write_lock:
        with open(LOG_FILE, "a", encoding="utf-8") as f:
            f.write(banner)
            f.flush()
    sys.stdout.write(banner)
    sys.stdout.flush()

    t_udp = threading.Thread(target=udp_worker, args=(args.host, args.port), daemon=True)
    t_tcp = threading.Thread(target=tcp_worker, args=(args.host, args.port), daemon=True)
    t_udp.start()
    t_tcp.start()

    try:
        while True:
            t_udp.join(timeout=1.0)
    except KeyboardInterrupt:
        return 0
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
