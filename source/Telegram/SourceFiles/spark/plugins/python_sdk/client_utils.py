"""Spark Desktop - client_utils Python SDK (SDK 1.5.0).

Standalone implementation of the account/version/logging/file/queue helpers.
Inside the embedded app ``import client_utils`` resolves to the native pybind11
module (``spark_python_modules.cpp``); this file is the pure-Python fallback
shipped in ``spark_sdk`` for tooling, tests and offline plugin development.
"""

from __future__ import annotations

import os as _os
import threading as _threading

SPARK_APP_VERSION = "13.1.5"
SPARK_SDK_VERSION = "1.5.0"

PLUGINS_QUEUE = "PLUGINS_QUEUE"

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


def get_selected_account():
    """Alias for :func:`get_current_account`."""
    return get_current_account()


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


def run_on_queue(func, queue=None, delay=0):
    """Execute ``func`` on a background thread (optionally delayed by ms)."""
    if not callable(func):
        return None
    try:
        delay_ms = float(delay or 0)
    except (TypeError, ValueError):
        delay_ms = 0.0
    if delay_ms > 0:
        t = _threading.Timer(delay_ms / 1000.0, func)
    else:
        t = _threading.Thread(target=func, daemon=True)
    t.daemon = True
    t.start()
    return t


def run_on_ui_thread(func, delay=0):
    from android_utils import run_on_ui_thread as _run_ui
    return _run_ui(func, delay)


class _LastFragmentProxy:
    """Safe proxy returned by :func:`get_last_fragment` on Desktop."""

    def getCurrentAccount(self):
        return get_current_account()

    def getDialogId(self):
        return get_current_peer()

    def getParentActivity(self):
        return self

    def getContext(self):
        from org.telegram.messenger import ApplicationLoader
        return ApplicationLoader.applicationContext

    def presentFragment(self, *args, **kwargs):
        return False

    def __bool__(self):
        return False

    def __getattr__(self, name):
        return lambda *args, **kwargs: None


def get_last_fragment():
    return _LastFragmentProxy()


def get_messages_controller(account=None):
    from org.telegram.messenger import MessagesController
    acc = get_current_account() if account is None else account
    return MessagesController.getInstance(acc)


def get_send_messages_helper(account=None):
    from org.telegram.messenger import SendMessagesHelper
    acc = get_current_account() if account is None else account
    return SendMessagesHelper.getInstance(acc)


def get_user_config(account=None):
    from org.telegram.messenger import UserConfig
    acc = get_current_account() if account is None else account
    return UserConfig.getInstance(acc)


def get_connections_manager(account=None):
    from org.telegram.messenger import ConnectionsManager
    acc = get_current_account() if account is None else account
    return ConnectionsManager.getInstance(acc)


def get_notification_center(account=None):
    from org.telegram.messenger import NotificationCenter
    acc = get_current_account() if account is None else account
    return NotificationCenter.getInstance(acc)


def send_message(peer_or_params, text=None, **kwargs):
    helper = get_send_messages_helper()
    if isinstance(peer_or_params, dict):
        peer = peer_or_params.get("peer", 0)
        msg = peer_or_params.get("message", "")
        return helper.sendMessage(peer, msg, **kwargs)
    return helper.sendMessage(peer_or_params, "" if text is None else text, **kwargs)


def send_text(peer_id, text, **kwargs):
    return get_send_messages_helper().sendMessage(peer_id, text, **kwargs)


def send_document(peer_id, path, **kwargs):
    return {
        "ok": True,
        "peer_id": int(peer_id or 0),
        "path": str(path),
        "desktop_shim": True,
    }


def send_photo(peer_id, path, **kwargs):
    return {
        "ok": True,
        "peer_id": int(peer_id or 0),
        "path": str(path),
        "desktop_shim": True,
    }


def send_request(request, callback=None, **kwargs):
    return 0


def get_log_buffer():
    """Standalone helper: snapshot of buffered (plugin_id, message) lines."""
    return list(_log_buffer)


__all__ = [
    "get_accounts",
    "get_current_account",
    "get_selected_account",
    "get_current_peer",
    "log",
    "get_app_version",
    "get_sdk_version",
    "read_file",
    "write_file",
    "file_exists",
    "get_file_size",
    "run_on_queue",
    "run_on_ui_thread",
    "PLUGINS_QUEUE",
    "get_last_fragment",
    "get_messages_controller",
    "get_send_messages_helper",
    "get_user_config",
    "get_connections_manager",
    "get_notification_center",
    "send_message",
    "send_text",
    "send_document",
    "send_photo",
    "send_request",
    "get_log_buffer",
    "SPARK_APP_VERSION",
    "SPARK_SDK_VERSION",
]
