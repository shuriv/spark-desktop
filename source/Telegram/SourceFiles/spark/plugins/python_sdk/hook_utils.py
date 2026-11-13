"""Spark Desktop - hook_utils Python SDK shim (SDK 1.4.3.10).

exteraGram plugins use ``hook_utils.hook_method`` for Android JVM / Xposed
hooks. Those cannot run on Desktop: every UI hook is a no-op that returns an
:class:`Unhook` handle and logs the exact warning
``"Skipped Android JVM UI hook on Desktop"``. Non-UI hooks are still accepted
and kept in a registry via :func:`register_non_ui_hook` so desktop-side code
can consult them.

This module also installs a synthetic ``java`` / ``java.jclass`` package into
``sys.modules`` so ``from java import jclass`` / ``import java.jclass`` imports
from Android-oriented (Profile B) plugins succeed without a JVM.
"""

from __future__ import annotations

import sys as _sys
import types as _types

WARNING = "Skipped Android JVM UI hook on Desktop"

_non_ui_hooks = {}
_shim_log = []


class Unhook:
    """Opaque handle returned by :func:`hook_method`."""

    def __init__(self, target=None):
        self.target = target
        self.active = True

    def unhook(self):
        if self.active:
            self.active = False
            _non_ui_hooks.pop(self.target, None)
        return True

    def __call__(self):
        return self.unhook()

    def __bool__(self):
        return self.active

    def __repr__(self):
        return "Unhook(target=%r, active=%r)" % (self.target, self.active)


def _log_warning():
    _shim_log.append(WARNING)
    try:
        from client_utils import log
        log(WARNING)
    except Exception:
        try:
            _sys.stdout.write(WARNING + "\n")
        except Exception:
            pass


def _target_name(first):
    if isinstance(first, str):
        return first
    return (getattr(first, "__name__", "")
        or getattr(first, "__class__", type(first)).__name__)


def hook_method(*args, **kwargs):
    """No-op Android JVM UI hook. Returns an :class:`Unhook` handle.

    The first positional argument (or ``class_name`` / ``target`` keyword) is
    captured only for diagnostics; it is never used to touch a real class.
    """
    if args:
        target = _target_name(args[0])
    else:
        target = str(kwargs.get("class_name") or kwargs.get("target") or "")
    _log_warning()
    return Unhook(target)


def unhook(handle):
    """Release a previously returned :class:`Unhook` handle."""
    if isinstance(handle, Unhook):
        return handle.unhook()
    return True


def register_non_ui_hook(name, callback, *args, **kwargs):
    """Register a NON-UI hook that desktop code may still consult.

    Unlike :func:`hook_method`, this retains the callable so non-UI hooks are
    not silently lost; a UI-style hook is still skipped and returns an Unhook.
    """
    _non_ui_hooks[name] = callback
    handle = Unhook(name)
    return handle


def get_registered_hooks():
    return dict(_non_ui_hooks)


def get_shim_log():
    return list(_shim_log)


# ---------------------------------------------------------------------------
# Synthetic java / java.jclass package (Profile B imports).
# ---------------------------------------------------------------------------

class _JClassPlaceholder:
    """Inert stand-in for ``java.jclass.jclass(name)`` results."""

    def __init__(self, name=""):
        self.__name__ = name or "java.lang.Object"
        self.name = self.__name__

    def __call__(self, *args, **kwargs):
        return _JObjectPlaceholder(self.__name__)

    def __getattr__(self, item):
        return _JClassPlaceholder(self.__name__ + "." + item)

    def __repr__(self):
        return "<java.jclass %s (desktop shim)>" % self.__name__


class _JObjectPlaceholder:
    """Inert stand-in for a java object instance."""

    def __init__(self, class_name=""):
        self._class_name = class_name
        self.class_name = class_name

    def __getattr__(self, item):
        return _JObjectPlaceholder(self._class_name)

    def __call__(self, *args, **kwargs):
        return None

    def __repr__(self):
        return "<java object %s (desktop shim)>" % self._class_name


def _jclass(name=None, *args, **kwargs):
    return _JClassPlaceholder(name)


def _install_java_shim():
    if "java" not in _sys.modules:
        java_pkg = _types.ModuleType("java")
        java_pkg.__path__ = []  # mark as a package so java.jclass imports work
        _sys.modules["java"] = java_pkg
    java_pkg = _sys.modules["java"]
    java_pkg.jclass = _jclass

    jclass_mod = _types.ModuleType("java.jclass")
    jclass_mod.jclass = _jclass
    jclass_mod.JClass = _JClassPlaceholder
    jclass_mod.__all__ = ["jclass", "JClass"]
    _sys.modules["java.jclass"] = jclass_mod
    java_pkg.jclass_mod = jclass_mod


_install_java_shim()

__all__ = [
    "WARNING",
    "Unhook",
    "hook_method",
    "unhook",
    "register_non_ui_hook",
    "get_registered_hooks",
    "get_shim_log",
    "jclass",
    "JClass",
]

# Convenience re-exports matching `from java.jclass import jclass` usage.
jclass = _jclass
JClass = _JClassPlaceholder
