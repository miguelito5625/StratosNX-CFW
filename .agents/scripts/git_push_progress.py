#!/usr/bin/env python3
"""
Script de push con barra de progreso en tiempo real para StarDust CFW Pack.
Repositorio remoto objetivo: https://github.com/miguelito5625/Stardust-XCI-LOADER
"""

from __future__ import annotations

import os
import re
import subprocess
import sys
import time
from typing import Optional

TARGET_REPO_URL = "https://github.com/miguelito5625/Stardust-XCI-LOADER.git"
REMOTE_NAME = "origin"
BAR_WIDTH = 28

PHASE_LABELS = {
    "Enumerating objects": "Enumerando objetos",
    "Counting objects": "Contando objetos",
    "Compressing objects": "Comprimiendo archivos",
    "Writing objects": "Subiendo al repositorio",
    "Resolving deltas": "Resolviendo deltas",
}

PROGRESS_RE = re.compile(
    r"^(?P<phase>Enumerating objects|Counting objects|Compressing objects|Writing objects|Resolving deltas):\s+"
    r"(?:(?P<pct>\d+)%\s+\((?P<cur>\d+)/(?P<tot>\d+)\)|(?P<count>\d+))"
    r"(?:,\s*(?P<extra>.*))?$"
)


def configure_utf8_output() -> None:
    if hasattr(sys.stdout, "reconfigure"):
        sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    if hasattr(sys.stderr, "reconfigure"):
        sys.stderr.reconfigure(encoding="utf-8", errors="replace")


def build_env() -> dict[str, str]:
    env = os.environ.copy()
    git_bin = r"C:\Program Files\Git\bin"
    current_path = env.get("PATH", "")
    if os.path.isdir(git_bin) and git_bin.lower() not in current_path.lower():
        env["PATH"] = f"{git_bin};{current_path}"
    env["GIT_TERMINAL_PROMPT"] = "0"
    return env


def run_git(args: list[str], env: dict[str, str], check: bool = False) -> subprocess.CompletedProcess[str]:
    return subprocess.run(
        ["git", *args],
        env=env,
        text=True,
        encoding="utf-8",
        errors="replace",
        capture_output=True,
        check=check,
    )


def ensure_remote(env: dict[str, str]) -> None:
    res = run_git(["remote", "get-url", REMOTE_NAME], env)
    if res.returncode != 0:
        print(f"[Git] Configurando remoto '{REMOTE_NAME}' -> {TARGET_REPO_URL}", flush=True)
        add_res = run_git(["remote", "add", REMOTE_NAME, TARGET_REPO_URL], env)
        if add_res.returncode != 0:
            raise RuntimeError(f"No se pudo agregar el remoto '{REMOTE_NAME}': {add_res.stderr.strip()}")
        return

    current_url = res.stdout.strip()
    normalized_current = current_url.rstrip("/").removesuffix(".git").lower()
    normalized_target = TARGET_REPO_URL.rstrip("/").removesuffix(".git").lower()
    if normalized_current != normalized_target:
        print(
            f"[Git] Actualizando URL de remoto '{REMOTE_NAME}': {current_url} -> {TARGET_REPO_URL}",
            flush=True,
        )
        set_res = run_git(["remote", "set-url", REMOTE_NAME, TARGET_REPO_URL], env)
        if set_res.returncode != 0:
            raise RuntimeError(f"No se pudo actualizar el remoto '{REMOTE_NAME}': {set_res.stderr.strip()}")


def get_current_branch(env: dict[str, str]) -> str:
    res = run_git(["branch", "--show-current"], env)
    branch = res.stdout.strip()
    if not branch:
        raise RuntimeError("No se detectó una rama activa (HEAD desconectado).")
    return branch


def print_pending_summary(branch: str, env: dict[str, str]) -> None:
    upstream_check = run_git(["rev-parse", "--abbrev-ref", "--symbolic-full-name", "@{u}"], env)
    if upstream_check.returncode == 0:
        upstream = upstream_check.stdout.strip()
        commits = run_git(["rev-list", "--count", f"{upstream}..HEAD"], env).stdout.strip() or "0"
        stat = run_git(["diff", "--shortstat", f"{upstream}..HEAD"], env).stdout.strip()
        print(f"[Git] Rama: {branch} -> {REMOTE_NAME}/{branch} | Commits pendientes: {commits}", flush=True)
        if stat:
            print(f"[Git] Resumen de cambios: {stat}", flush=True)
    else:
        total_files_res = run_git(["ls-files"], env)
        total_files = len([line for line in total_files_res.stdout.splitlines() if line.strip()])
        print(
            f"[Git] Primer push de la rama '{branch}' hacia {TARGET_REPO_URL} "
            f"({total_files} archivos rastreados en el repositorio).",
            flush=True,
        )


def render_bar(pct: int) -> str:
    pct_clamped = max(0, min(100, pct))
    filled = int(round((pct_clamped / 100.0) * BAR_WIDTH))
    return f"[{'#' * filled}{'-' * (BAR_WIDTH - filled)}] {pct_clamped:3d}%"


def parse_and_display(
    raw_line: str,
    last_state: dict[str, object],
) -> None:
    line = raw_line.strip()
    if not line:
        return

    # Eliminar prefijo "remote: " si existe
    is_remote = line.startswith("remote:")
    clean_line = line[len("remote:"):].strip() if is_remote else line

    match = PROGRESS_RE.match(clean_line)
    now = time.monotonic()

    if match:
        phase = match.group("phase")
        label = PHASE_LABELS.get(phase, phase)
        if is_remote:
            label = f"Remoto - {label}"

        pct_str = match.group("pct")
        extra = (match.group("extra") or "").strip()
        is_done = "done" in extra.lower()

        if pct_str is not None:
            pct = int(pct_str)
            cur = match.group("cur")
            tot = match.group("tot")
            last_phase: Optional[str] = last_state.get("phase")  # type: ignore[assignment]
            last_pct: int = last_state.get("pct", -1)  # type: ignore[assignment]
            last_ts: float = last_state.get("ts", 0.0)  # type: ignore[assignment]

            # Emitir en tiempo real: cambio de fase, avance >= 2%, cada >= 1s, o al finalizar (100% / done)
            should_emit = (
                phase != last_phase
                or is_done
                or pct == 100
                or abs(pct - last_pct) >= 2
                or (now - last_ts) >= 1.0
            )
            if should_emit:
                extra_clean = extra.replace(", done.", "").replace("done.", "").strip(" ,")
                bar = render_bar(pct)
                detail = f"({cur}/{tot})"
                if extra_clean:
                    detail += f" | {extra_clean}"
                suffix = " [OK]" if is_done else ""
                print(f"{bar} | {label}: {detail}{suffix}", flush=True)
                last_state["phase"] = phase
                last_state["pct"] = pct
                last_state["ts"] = now
        else:
            count = match.group("count")
            last_ts = last_state.get("ts", 0.0)  # type: ignore[assignment]
            if is_done or (now - last_ts) >= 1.0 or phase != last_state.get("phase"):
                suffix = " [OK]" if is_done else "..."
                print(f"[{'~' * BAR_WIDTH}] ---% | {label}: {count} objetos{suffix}", flush=True)
                last_state["phase"] = phase
                last_state["pct"] = -1
                last_state["ts"] = now
        return

    # Mensajes informativos o errores relevantes de git
    if any(
        token in line
        for token in (
            "To https://",
            "branch '",
            "Everything up-to-date",
            "Total ",
            "error:",
            "fatal:",
            "remote:",
            "-> ",
            "* [new branch]",
        )
    ):
        print(f"[Git] {line}", flush=True)


def stream_git_push(branch: str, env: dict[str, str]) -> int:
    cmd = ["git", "push", "--progress", "-u", REMOTE_NAME, branch]
    print(f"[Git] Ejecutando: {' '.join(cmd)}", flush=True)

    proc = subprocess.Popen(
        cmd,
        env=env,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        bufsize=0,
    )

    assert proc.stdout is not None
    buffer = bytearray()
    last_state: dict[str, object] = {"phase": None, "pct": -1, "ts": 0.0}

    while True:
        chunk = proc.stdout.read(256)
        if not chunk:
            break
        for byte in chunk:
            if byte in (10, 13):  # \n o \r
                if buffer:
                    text = buffer.decode("utf-8", errors="replace")
                    parse_and_display(text, last_state)
                    buffer.clear()
            else:
                buffer.append(byte)

    if buffer:
        parse_and_display(buffer.decode("utf-8", errors="replace"), last_state)

    return proc.wait()


def main() -> int:
    configure_utf8_output()
    env = build_env()

    try:
        ensure_remote(env)
        branch = get_current_branch(env)
        print_pending_summary(branch, env)
        start = time.monotonic()
        rc = stream_git_push(branch, env)
        elapsed = time.monotonic() - start
        if rc == 0:
            head_sha = run_git(["rev-parse", "--short", "HEAD"], env).stdout.strip()
            print(
                f"{render_bar(100)} | Push completado en {elapsed:.1f}s "
                f"(commit {head_sha} -> {TARGET_REPO_URL})",
                flush=True,
            )
        else:
            print(
                f"[Git] ERROR: git push finalizó con código {rc} tras {elapsed:.1f}s.",
                flush=True,
            )
        return rc
    except Exception as exc:
        print(f"[Git] ERROR: {exc}", flush=True)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
