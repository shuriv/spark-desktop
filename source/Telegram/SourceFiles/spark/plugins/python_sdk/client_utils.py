"""Spark Desktop - client_utils Python SDK (SDK 1.4.3.10).

Standalone implementation of the account/version/logging/file helpers. Inside
the embedded app ``import client_utils`` resolves to the native pybind11 module
(``spark_python_modules.cpp``) which uses the real HostAdapter and
SparkSettings; this file is the pure-Python fallback shipped in ``spark_sdk``
for tooling, tests and offline plugin development. The public surface is
identical in both modes.
"""

from __future__ import annotations

import os as _os
import sys as _sys

SPARK_APP_VERSION = "12.5.1"
SPARK_SDK_VERSION = "1.4.3.10"

# Mutable in-memory state used by the standalone fallback. The engine updates
# these before dispatching events in a real session; defaults are safe.
_active_account = 0
_active_peer = 0
_accounts = [0]
_log_buffer = []


def get_accounts():
    """Return a list of the active account ids."""
    return list(_accounts)


def get_current_account():
    """Return the currently active account id."""
    return int(_active_account)


def get_current_peer():
    """Return the currently active peer id (extra desktop helper)."""
    return int(_active_peer)


def log(message, plugin_id="system"):
    """Append a line to the plugin console log and return None."""
    _log_buffer.append((str(plugin_id), str(message)))
    return None


def get_app_version():
    """Return the Spark Desktop / exteraGram compatibility app version."""
    return SPARK_APP_VERSION


def get_sdk_version():
    """Return the plugin SDK version implemented here."""
    return SPARK_SDK_VERSION


def read_file(path):
    """Read a UTF-8 text file, returning '' on failure."""
    try:
        with open(str(path), "r", encoding="utf-8") as handle:
            return handle.read()
    except OSError:
        return ""


def write_file(path, data):
    """Write a UTF-8 text file, returning True on success."""
    try:
        with open(str(path), "w", encoding="utf-8") as handle:
            handle.write(str(data))
        return True
    except OSError:
        return False


def file_exists(path):
    return _os.path.exists(str(path))


def get_file_size(path):
    try:
        return _os.path.getsize(str(path))
    except OSError:
        return 0


def get_log_buffer():
    """Standalone helper: snapshot of buffered (plugin_id, message) lines."""
    return list(_log_buffer)


__all__ = [
    "get_accounts",
    "get_current_account",
    "get_current_peer",
    "log",
    "get_app_version",
    "get_sdk_version",
    "read_file",
    "write_file",
    "file_exists",
    "get_file_size",
    "get_log_buffer",
    "SPARK_APP_VERSION",
    "SPARK_SDK_VERSION",
]
