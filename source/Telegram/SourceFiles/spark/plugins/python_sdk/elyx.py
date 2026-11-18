"""Spark Desktop - ``elyx`` runtime module for .elyx and .eaf plugin bundles.

Provides ``elyx.settings``, ``elyx.strings``, and ``elyx.assets`` backed by the
plugin's extracted archive directory and Spark's per-account storage.
"""

from __future__ import annotations

import json as _json
import os as _os
import sys as _sys
import threading as _threading

import yaml as _yaml

_lock = _threading.RLock()
_contexts: dict[str, dict] = {}
_tl = _threading.local()
_fallback_settings: dict[tuple[str, str], object] = {}


def _load_locale_file(path: str) -> dict:
    if not path or not _os.path.isfile(path):
        return {}
    try:
        with open(path, "r", encoding="utf-8") as handle:
            raw = handle.read()
        if path.lower().endswith(".json"):
            data = _json.loads(raw.lstrip("\ufeff") or "{}")
        else:
            data = _yaml.safe_load(raw)
        return data if isinstance(data, dict) else {}
    except Exception:
        return {}


def _load_strings_from_dir(strings_dir: str, lang: str) -> dict[str, str]:
    if not strings_dir or not _os.path.isdir(strings_dir):
        return {}
    candidates = []
    norm_lang = (lang or "en").lower().split("-")[0].split("_")[0]
    for code in (norm_lang, "en", "ru"):
        for ext in ("yml", "yaml", "json"):
            candidates.append(_os.path.join(strings_dir, f"strings_{code}.{ext}"))
    try:
        for name in sorted(_os.listdir(strings_dir)):
            if name.startswith("strings_") and name.endswith((".yml", ".yaml", ".json")):
                candidates.append(_os.path.join(strings_dir, name))
    except OSError:
        pass

    merged: dict[str, str] = {}
    # Load fallbacks in reverse priority so preferred language overrides.
    seen = set()
    ordered = []
    for cand in candidates:
        norm = _os.path.normcase(_os.path.abspath(cand))
        if norm not in seen and _os.path.isfile(cand):
            seen.add(norm)
            ordered.append(cand)
    for cand in reversed(ordered):
        data = _load_locale_file(cand)
        for k, v in data.items():
            if v is not None:
                merged[str(k)] = str(v)
    return merged


def _register_plugin(plugin_id: str, strings_dir: str = "",
                     assets_dir: str = "", extract_dir: str = "",
                     lang: str = "en") -> None:
    if not plugin_id:
        return
    loaded_strings = _load_strings_from_dir(strings_dir, lang)
    with _lock:
        _contexts[plugin_id] = {
            "plugin_id": plugin_id,
            "strings_dir": strings_dir or "",
            "assets_dir": assets_dir or "",
            "extract_dir": _os.path.normcase(_os.path.abspath(extract_dir)) if extract_dir else "",
            "lang": lang or "en",
            "strings": loaded_strings,
        }


def _unregister_plugin(plugin_id: str) -> None:
    with _lock:
        _contexts.pop(plugin_id, None)


def _set_active_plugin(plugin_id: str | None) -> None:
    _tl.plugin_id = plugin_id or ""


def _resolve_plugin_id() -> str:
    try:
        frame = _sys._getframe(2)
    except Exception:
        frame = None

    depth = 0
    while frame is not None and depth < 24:
        g = frame.f_globals
        pid = g.get("__spark_plugin_id__")
        if isinstance(pid, str) and pid:
            return pid
        loc_self = frame.f_locals.get("self")
        if loc_self is not None:
            spid = getattr(loc_self, "_spark_plugin_id", None)
            if isinstance(spid, str) and spid:
                return spid
        fpath = g.get("__file__") or frame.f_code.co_filename
        if isinstance(fpath, str) and fpath:
            norm_path = _os.path.normcase(_os.path.abspath(fpath))
            with _lock:
                for ctx_id, ctx in _contexts.items():
                    edir = ctx.get("extract_dir")
                    if edir and norm_path.startswith(edir + _os.sep):
                        return ctx_id
        frame = frame.f_back
        depth += 1

    active = getattr(_tl, "plugin_id", "")
    if active:
        return active
    with _lock:
        if len(_contexts) == 1:
            return next(iter(_contexts))
    return ""


def _current_ctx() -> dict:
    pid = _resolve_plugin_id()
    with _lock:
        return _contexts.get(pid, {})


class _ElyxSettings:
    """``elyx.settings`` storage proxy backed by Spark::Storage."""

    def _native(self):
        return _sys.modules.get("_spark_native_base_plugin")

    def get(self, key, default=None):
        pid = _resolve_plugin_id()
        skey = str(key)
        native = self._native()
        if native is not None and pid and hasattr(native, "_native_get_setting"):
            try:
                raw = native._native_get_setting(pid, skey, _json.dumps(default))
                if raw is None or raw == "":
                    return default
                return _json.loads(raw)
            except Exception:
                return default
        return _fallback_settings.get((pid, skey), default)

    def set(self, key, value) -> bool:
        pid = _resolve_plugin_id()
        skey = str(key)
        native = self._native()
        if native is not None and pid and hasattr(native, "_native_set_setting"):
            try:
                native._native_set_setting(pid, skey, _json.dumps(value))
                return True
            except Exception:
                return False
        _fallback_settings[(pid, skey)] = value
        return True

    def delete(self, key) -> bool:
        pid = _resolve_plugin_id()
        skey = str(key)
        _fallback_settings.pop((pid, skey), None)
        return self.set(skey, None)


class _ElyxStrings:
    """``elyx.strings`` localized string table proxy."""

    def _table(self) -> dict[str, str]:
        return _current_ctx().get("strings", {})

    def get(self, key, default=None):
        return self._table().get(str(key), default)

    def __getitem__(self, key):
        table = self._table()
        skey = str(key)
        if skey in table:
            return table[skey]
        return skey

    def __contains__(self, key) -> bool:
        return str(key) in self._table()

    def keys(self):
        return self._table().keys()

    def items(self):
        return self._table().items()

    def values(self):
        return self._table().values()

    def all(self) -> dict[str, str]:
        return dict(self._table())


class ElyxAsset:
    """Represents a single asset file inside an extracted ``.elyx`` / ``.eaf`` bundle."""

    def __init__(self, path: str):
        self.path = str(path)

    def exists(self) -> bool:
        return bool(self.path and _os.path.isfile(self.path))

    def read_bytes(self) -> bytes:
        if not self.exists():
            return b""
        with open(self.path, "rb") as handle:
            return handle.read()

    def content_bytes(self) -> bytes:
        return self.read_bytes()

    def read_text(self, encoding: str = "utf-8") -> str:
        return self.read_bytes().decode(encoding, errors="replace")

    def __repr__(self) -> str:
        return f"ElyxAsset(path={self.path!r})"


class _ElyxAssets:
    """``elyx.assets`` bundle asset resolver."""

    def get(self, rel_path: str) -> ElyxAsset:
        ctx = _current_ctx()
        base = ctx.get("assets_dir") or ctx.get("extract_dir") or ""
        clean = str(rel_path).lstrip("/\\")
        if base:
            candidate = _os.path.normpath(_os.path.join(base, clean))
            base_real = _os.path.normcase(_os.path.abspath(base))
            cand_real = _os.path.normcase(_os.path.abspath(candidate))
            if cand_real == base_real or cand_real.startswith(base_real + _os.sep):
                if _os.path.isfile(candidate):
                    return ElyxAsset(candidate)
            edir = ctx.get("extract_dir") or ""
            if edir:
                alt = _os.path.normpath(_os.path.join(edir, clean))
                alt_real = _os.path.normcase(_os.path.abspath(alt))
                if alt_real.startswith(edir + _os.sep):
                    return ElyxAsset(alt)
            return ElyxAsset(candidate)
        return ElyxAsset("")


settings = _ElyxSettings()
strings = _ElyxStrings()
assets = _ElyxAssets()

__all__ = [
    "settings",
    "strings",
    "assets",
    "ElyxAsset",
]
