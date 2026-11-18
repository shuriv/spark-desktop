#!/usr/bin/env python3
"""Spark Desktop local named-pipe CLI client (#35).

Zero third-party dependencies: uses Win32 CreateFileW / WaitNamedPipeW /
WriteFile / ReadFile via ctypes against ``\\\\.\\pipe\\spark_desktop``.
"""

from __future__ import annotations

import argparse
import ctypes
from ctypes import wintypes
import json
import os
from pathlib import Path
import sys
import time
from typing import Any


DEFAULT_PIPE_NAME = r"\\.\pipe\spark_desktop"

GENERIC_READ = 0x80000000
GENERIC_WRITE = 0x40000000
OPEN_EXISTING = 3
INVALID_HANDLE_VALUE = wintypes.HANDLE(-1).value

ERROR_FILE_NOT_FOUND = 2
ERROR_BROKEN_PIPE = 109
ERROR_PIPE_BUSY = 231
ERROR_MORE_DATA = 234


def _candidate_token_paths() -> list[Path]:
    candidates: list[Path] = []
    env_file = os.environ.get("SPARK_IPC_TOKEN_FILE", "").strip()
    if env_file:
        candidates.append(Path(env_file))
    profile_dir = os.environ.get("SPARK_PROFILE_DIR", "").strip()
    if profile_dir:
        candidates.append(Path(profile_dir) / "SparkDesktop" / "ipc.token")
    appdata = os.environ.get("APPDATA", "").strip()
    if appdata:
        candidates.append(Path(appdata) / "SparkDesktop" / "ipc.token")
        candidates.append(Path(appdata) / "Telegram Desktop" / "SparkDesktop" / "ipc.token")
        candidates.append(Path(appdata) / "Spark" / "SparkDesktop" / "ipc.token")
    local_appdata = os.environ.get("LOCALAPPDATA", "").strip()
    if local_appdata:
        candidates.append(Path(local_appdata) / "SparkDesktop" / "ipc.token")
    return candidates


def resolve_token(explicit_token: str | None, explicit_token_file: str | None) -> str:
    if explicit_token:
        token = explicit_token.strip()
        if not token:
            raise ValueError("Empty --token supplied.")
        return token

    env_token = os.environ.get("SPARK_IPC_TOKEN", "").strip()
    if env_token and not explicit_token_file:
        return env_token

    if explicit_token_file:
        path = Path(explicit_token_file).expanduser()
        if not path.is_file():
            raise FileNotFoundError(f"IPC token file not found: {path}")
        token = path.read_text(encoding="utf-8").strip()
        if not token:
            raise ValueError(f"IPC token file is empty: {path}")
        return token

    for candidate in _candidate_token_paths():
        if candidate.is_file():
            token = candidate.read_text(encoding="utf-8").strip()
            if token:
                return token

    searched = ", ".join(str(p) for p in _candidate_token_paths())
    raise FileNotFoundError(
        "Could not locate Spark IPC token file. Enable 'Local Named-Pipe CLI IPC' "
        "in Spark Settings first, or pass --token / --token-file. "
        f"Searched: {searched}"
    )


def send_pipe_request(pipe_name: str, payload: dict[str, Any], timeout_ms: int = 5000) -> dict[str, Any]:
    if sys.platform != "win32":
        raise OSError("spark_cli.py requires Windows (Win32 named pipes).")

    kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)

    kernel32.CreateFileW.argtypes = [
        wintypes.LPCWSTR,
        wintypes.DWORD,
        wintypes.DWORD,
        wintypes.LPVOID,
        wintypes.DWORD,
        wintypes.DWORD,
        wintypes.HANDLE,
    ]
    kernel32.CreateFileW.restype = wintypes.HANDLE

    kernel32.WaitNamedPipeW.argtypes = [wintypes.LPCWSTR, wintypes.DWORD]
    kernel32.WaitNamedPipeW.restype = wintypes.BOOL

    kernel32.WriteFile.argtypes = [
        wintypes.HANDLE,
        wintypes.LPCVOID,
        wintypes.DWORD,
        ctypes.POINTER(wintypes.DWORD),
        wintypes.LPVOID,
    ]
    kernel32.WriteFile.restype = wintypes.BOOL

    kernel32.ReadFile.argtypes = [
        wintypes.HANDLE,
        wintypes.LPVOID,
        wintypes.DWORD,
        ctypes.POINTER(wintypes.DWORD),
        wintypes.LPVOID,
    ]
    kernel32.ReadFile.restype = wintypes.BOOL

    kernel32.CloseHandle.argtypes = [wintypes.HANDLE]
    kernel32.CloseHandle.restype = wintypes.BOOL

    deadline = time.monotonic() + (timeout_ms / 1000.0)
    handle = INVALID_HANDLE_VALUE
    while True:
        ctypes.set_last_error(0)
        handle = kernel32.CreateFileW(
            pipe_name,
            GENERIC_READ | GENERIC_WRITE,
            0,
            None,
            OPEN_EXISTING,
            0,
            None,
        )
        if handle != INVALID_HANDLE_VALUE:
            break
        err = ctypes.get_last_error()
        if err == ERROR_PIPE_BUSY and time.monotonic() < deadline:
            remaining_ms = max(50, int((deadline - time.monotonic()) * 1000))
            kernel32.WaitNamedPipeW(pipe_name, min(remaining_ms, 1000))
            continue
        if err == ERROR_FILE_NOT_FOUND:
            raise ConnectionRefusedError(
                f"Spark Desktop IPC pipe '{pipe_name}' is not listening. "
                "Make sure Spark Desktop is running with 'Local Named-Pipe CLI IPC' enabled."
            )
        raise ctypes.WinError(err)

    try:
        raw_out = (json.dumps(payload, separators=(",", ":")) + "\n").encode("utf-8")
        total_written = 0
        while total_written < len(raw_out):
            written = wintypes.DWORD(0)
            chunk = raw_out[total_written:]
            buf = ctypes.create_string_buffer(chunk, len(chunk))
            ok = kernel32.WriteFile(
                handle,
                buf,
                len(chunk),
                ctypes.byref(written),
                None,
            )
            if not ok:
                raise ctypes.WinError(ctypes.get_last_error())
            if written.value == 0:
                raise OSError("WriteFile wrote 0 bytes to named pipe.")
            total_written += written.value

        chunks: list[bytes] = []
        read_buf = ctypes.create_string_buffer(4096)
        while True:
            bytes_read = wintypes.DWORD(0)
            ctypes.set_last_error(0)
            ok = kernel32.ReadFile(
                handle,
                read_buf,
                len(read_buf),
                ctypes.byref(bytes_read),
                None,
            )
            err = ctypes.get_last_error()
            if bytes_read.value > 0:
                chunks.append(read_buf.raw[: bytes_read.value])
                if b"\n" in chunks[-1]:
                    break
            if not ok:
                if err == ERROR_MORE_DATA:
                    continue
                if err == ERROR_BROKEN_PIPE and chunks:
                    break
                raise ctypes.WinError(err)
            if bytes_read.value == 0:
                break
    finally:
        kernel32.CloseHandle(handle)

    raw_resp = b"".join(chunks).decode("utf-8", errors="replace").strip()
    if not raw_resp:
        raise RuntimeError("Empty response received from Spark Desktop IPC server.")
    first_line = raw_resp.splitlines()[0]
    parsed = json.loads(first_line)
    if not isinstance(parsed, dict):
        raise RuntimeError(f"Unexpected IPC response shape: {first_line}")
    return parsed


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        prog="spark_cli.py",
        description="Authenticated local Win32 named-pipe CLI for Spark Desktop.",
    )
    parser.add_argument(
        "--pipe",
        default=DEFAULT_PIPE_NAME,
        help=f"Named pipe path (default: {DEFAULT_PIPE_NAME})",
    )
    parser.add_argument(
        "--token",
        default=None,
        help="Explicit IPC auth token (overrides --token-file and auto-detection).",
    )
    parser.add_argument(
        "--token-file",
        default=None,
        help="Path to ipc.token (defaults to %%APPDATA%%\\SparkDesktop\\ipc.token).",
    )
    parser.add_argument(
        "--timeout-ms",
        type=int,
        default=5000,
        help="Pipe wait timeout in milliseconds (default: 5000).",
    )
    parser.add_argument(
        "--json",
        action="store_true",
        help="Print raw JSON response.",
    )

    sub = parser.add_subparsers(dest="command", required=True)
    sub.add_parser("ping", help="Check IPC server liveness.")
    sub.add_parser("status", help="Query ghost, streamer, and active account status.")

    ghost_p = sub.add_parser("ghost", help="Enable or disable global Ghost Mode.")
    ghost_p.add_argument("state", choices=("on", "off"))

    streamer_p = sub.add_parser("streamer", help="Enable or disable Streamer Mode.")
    streamer_p.add_argument("state", choices=("on", "off"))

    sub.add_parser("unread", help="Get unread chats summary across active accounts.")

    open_p = sub.add_parser("open", help="Open a peer/chat by numeric peer_id.")
    open_p.add_argument("peer_id", type=int, help="Numeric Telegram peer_id.")
    return parser


def build_command_payload(args: argparse.Namespace, token: str) -> dict[str, Any]:
    cmd = args.command
    if cmd == "ping":
        return {"token": token, "cmd": "ping"}
    if cmd == "status":
        return {"token": token, "cmd": "status"}
    if cmd == "ghost":
        return {"token": token, "cmd": "set_ghost", "enabled": args.state == "on"}
    if cmd == "streamer":
        return {"token": token, "cmd": "set_streamer", "enabled": args.state == "on"}
    if cmd == "unread":
        return {"token": token, "cmd": "unread_summary"}
    if cmd == "open":
        return {"token": token, "cmd": "open_peer", "peer_id": int(args.peer_id)}
    raise ValueError(f"Unsupported command: {cmd}")


def format_human_response(cmd: str, resp: dict[str, Any]) -> str:
    if not resp.get("ok", False):
        err = resp.get("error", "Unknown IPC error")
        return f"ERROR: {err}"
    if cmd == "ping":
        return "pong"
    return json.dumps(resp, indent=2, ensure_ascii=False)


def main(argv: list[str] | None = None) -> int:
    parser = build_parser()
    args = parser.parse_args(argv)
    try:
        token = resolve_token(args.token, args.token_file)
        payload = build_command_payload(args, token)
        resp = send_pipe_request(args.pipe, payload, timeout_ms=args.timeout_ms)
    except Exception as exc:
        print(f"spark_cli error: {exc}", file=sys.stderr)
        return 2

    if args.json:
        print(json.dumps(resp, ensure_ascii=False))
    else:
        print(format_human_response(args.command, resp))
    return 0 if resp.get("ok", False) else 1


if __name__ == "__main__":
    raise SystemExit(main())
