"""Spark Desktop - ``ui.alert`` AlertDialogBuilder shim."""

from __future__ import annotations

import sys as _sys


class _AlertButtonProxy:
    def __init__(self, label=""):
        self.label = str(label or "")

    def setText(self, text):
        self.label = str(text or "")

    def setTextColor(self, *args, **kwargs):
        pass

    def setOnClickListener(self, *args, **kwargs):
        pass

    def __getattr__(self, name):
        return lambda *args, **kwargs: None


class AlertDialogBuilder:
    """exteraGram ``ui.alert.AlertDialogBuilder`` safe desktop shim."""

    ALERT_TYPE_MESSAGE = 0
    ALERT_TYPE_SPINNER = 1
    BUTTON_POSITIVE = -1
    BUTTON_NEGATIVE = -2
    BUTTON_NEUTRAL = -3

    def __init__(self, context=None, alert_type: int = 0, **kwargs):
        self.context = context
        self.alert_type = alert_type
        self._title = ""
        self._message = ""
        self._items = []
        self._view = None
        self._buttons = {}
        self._cancelable = True
        self._on_cancel = None
        self._on_dismiss = None
        self._shown = False

    def set_title(self, title):
        self._title = "" if title is None else str(title)
        return self

    def set_message(self, message):
        self._message = "" if message is None else str(message)
        return self

    def set_items(self, items, on_click=None):
        self._items = list(items) if items is not None else []
        return self

    def set_view(self, view):
        self._view = view
        return self

    def set_positive_button(self, text, listener=None):
        self._buttons[self.BUTTON_POSITIVE] = (str(text or ""), listener)
        return self

    def set_negative_button(self, text, listener=None):
        self._buttons[self.BUTTON_NEGATIVE] = (str(text or ""), listener)
        return self

    def set_neutral_button(self, text, listener=None):
        self._buttons[self.BUTTON_NEUTRAL] = (str(text or ""), listener)
        return self

    def set_cancelable(self, cancelable: bool):
        self._cancelable = bool(cancelable)
        return self

    def set_on_cancel_listener(self, listener):
        self._on_cancel = listener
        return self

    def set_on_dismiss_listener(self, listener):
        self._on_dismiss = listener
        return self

    def show(self):
        self._shown = True
        parts = [p for p in (self._title, self._message) if p]
        summary = ": ".join(parts)
        if summary:
            for mod_name in ("_spark_native_base_plugin", "client_utils"):
                mod = _sys.modules.get(mod_name)
                if mod is not None and hasattr(mod, "_native_show_toast"):
                    try:
                        mod._native_show_toast(summary)
                        break
                    except Exception:
                        pass
            try:
                from client_utils import log
                log(summary)
            except Exception:
                pass
        return self

    def create(self):
        return self

    def dismiss(self):
        self._shown = False
        if callable(self._on_dismiss):
            try:
                self._on_dismiss(self)
            except Exception:
                pass
        return None

    def cancel(self):
        self._shown = False
        if callable(self._on_cancel):
            try:
                self._on_cancel(self)
            except Exception:
                pass
        return None

    def get_button(self, which: int):
        entry = self._buttons.get(which)
        return _AlertButtonProxy(entry[0] if entry else "")

    def __getattr__(self, name):
        return lambda *args, **kwargs: self


__all__ = ["AlertDialogBuilder"]
