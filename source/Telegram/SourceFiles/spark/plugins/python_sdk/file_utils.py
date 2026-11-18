"""Spark Desktop - ``file_utils`` Python SDK module."""

from __future__ import annotations

import os as _os
import sys as _sys


def _native_mod():
    mod = _sys.modules.get("_spark_native_base_plugin")
    if mod is not None:
        return mod
    mod = _sys.modules.get("client_utils")
    if mod is not None and hasattr(mod, "_native_plugins_dir"):
        return mod
    return None


def get_plugins_dir() -> str:
    """Return the active Spark plugins directory."""
    native = _native_mod()
    if native is not None and hasattr(native, "_native_plugins_dir"):
        path = native._native_plugins_dir()
        if path:
            ensure_dir_exists(path)
            return path
    fallback = _os.path.join(_os.path.expanduser("~"), ".spark_plugins")
    ensure_dir_exists(fallback)
    return fallback


def get_files_dir() -> str:
    """Return a persistent per-app plugin data directory."""
    native = _native_mod()
    if native is not None and hasattr(native, "_native_app_data_dir"):
        base = native._native_app_data_dir()
        if base:
            path = _os.path.join(base, "plugin_files")
            ensure_dir_exists(path)
            return path
    path = _os.path.join(get_plugins_dir(), ".spark_files")
    ensure_dir_exists(path)
    return path


def get_cache_dir() -> str:
    """Return a cache directory for plugin use."""
    native = _native_mod()
    if native is not None and hasattr(native, "_native_app_data_dir"):
        base = native._native_app_data_dir()
        if base:
            path = _os.path.join(base, "plugin_cache")
            ensure_dir_exists(path)
            return path
    path = _os.path.join(get_plugins_dir(), ".spark_cache")
    ensure_dir_exists(path)
    return path


def ensure_dir_exists(path: str) -> str:
    """Create ``path`` (and parents) if missing and return it."""
    target = str(path)
    if target:
        _os.makedirs(target, exist_ok=True)
    return target


def read_file(path: str) -> str:
    """Read a UTF-8 text file, returning ``''`` on failure."""
    try:
        with open(str(path), "r", encoding="utf-8") as handle:
            return handle.read()
    except OSError:
        return ""


def write_file(path: str, data) -> bool:
    """Write text or bytes to ``path``, creating parent directories if needed."""
    try:
        target = str(path)
        parent = _os.path.dirname(target)
        if parent:
            _os.makedirs(parent, exist_ok=True)
        if isinstance(data, (bytes, bytearray)):
            with open(target, "wb") as handle:
                handle.write(bytes(data))
        else:
            with open(target, "w", encoding="utf-8") as handle:
                handle.write(str(data))
        return True
    except OSError:
        return False


__all__ = [
    "get_plugins_dir",
    "get_files_dir",
    "get_cache_dir",
    "ensure_dir_exists",
    "read_file",
    "write_file",
]
