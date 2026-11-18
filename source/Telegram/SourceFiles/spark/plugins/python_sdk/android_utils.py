"""Spark Desktop - ``android_utils`` Python SDK shim."""

from __future__ import annotations

import sys as _sys
import threading as _threading


def log(message, *args, plugin_id="system"):
    """Log a message through Spark's plugin console log."""
    text = str(message)
    if args:
        try:
            text = text % args
        except Exception:
            text = " ".join([text] + [str(a) for a in args])
    try:
        from client_utils import log as _client_log
        _client_log(text, plugin_id=plugin_id)
    except Exception:
        try:
            _sys.stdout.write(text + "\n")
        except Exception:
            pass
    return None


def run_on_ui_thread(func, delay=0):
    """Run ``func`` immediately or after ``delay`` milliseconds."""
    if not callable(func):
        return None
    try:
        delay_ms = float(delay or 0)
    except (TypeError, ValueError):
        delay_ms = 0.0
    if delay_ms > 0:
        timer = _threading.Timer(delay_ms / 1000.0, func)
        timer.daemon = True
        timer.start()
        return timer
    return func()


def copy_to_clipboard(text) -> bool:
    """Copy ``text`` to the Desktop clipboard via Spark's native bridge."""
    value = str(text)
    for mod_name in ("_spark_native_base_plugin", "client_utils"):
        mod = _sys.modules.get(mod_name)
        if mod is not None and hasattr(mod, "_native_copy_to_clipboard"):
            try:
                return bool(mod._native_copy_to_clipboard(value))
            except Exception:
                pass
    return False


class OnClickListener:
    """Desktop wrapper matching Android ``View.OnClickListener``."""

    def __init__(self, callback=None):
        self._callback = callback

    def onClick(self, *args, **kwargs):
        if callable(self._callback):
            return self._callback(*args, **kwargs)
        return None

    def __call__(self, *args, **kwargs):
        return self.onClick(*args, **kwargs)


class R:
    """Desktop wrapper matching ``java.lang.Runnable`` / ``android_utils.R``."""

    def __init__(self, callback=None):
        self._callback = callback

    def run(self):
        if callable(self._callback):
            return self._callback()
        return None

    def __call__(self, *args, **kwargs):
        return self.run()


__all__ = [
    "log",
    "run_on_ui_thread",
    "copy_to_clipboard",
    "OnClickListener",
    "R",
]
