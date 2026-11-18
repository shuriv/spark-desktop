"""Spark Desktop - ``ui.bulletin`` toast notification shim."""

from __future__ import annotations

import sys as _sys


class BulletinHandle:
    """Safe handle returned by :class:`BulletinHelper` methods."""

    def __init__(self, text: str = ""):
        self.text = text
        self.visible = True

    def hide(self):
        self.visible = False

    def dismiss(self):
        self.visible = False

    def show(self):
        self.visible = True
        return self

    def set_text(self, text: str):
        self.text = str(text)


def _emit_toast(message: str) -> BulletinHandle:
    text = str(message or "")
    for mod_name in ("_spark_native_base_plugin", "client_utils"):
        mod = _sys.modules.get(mod_name)
        if mod is not None and hasattr(mod, "_native_show_toast"):
            try:
                mod._native_show_toast(text)
                break
            except Exception:
                pass
    try:
        from client_utils import log
        log(text)
    except Exception:
        pass
    return BulletinHandle(text)


class BulletinHelper:
    """exteraGram ``ui.bulletin.BulletinHelper`` bridged to Spark Desktop toasts."""

    @staticmethod
    def show_info(message, fragment=None, **kwargs) -> BulletinHandle:
        return _emit_toast(str(message))

    @staticmethod
    def show_success(message, fragment=None, **kwargs) -> BulletinHandle:
        return _emit_toast(str(message))

    @staticmethod
    def show_error(message, fragment=None, **kwargs) -> BulletinHandle:
        return _emit_toast(str(message))

    @staticmethod
    def show_simple(message, icon=None, fragment=None, **kwargs) -> BulletinHandle:
        return _emit_toast(str(message))

    @staticmethod
    def show_with_button(message, icon=None, button_text=None, on_click=None,
                         fragment=None, **kwargs) -> BulletinHandle:
        return _emit_toast(str(message))


__all__ = ["BulletinHelper", "BulletinHandle"]
