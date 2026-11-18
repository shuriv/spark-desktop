"""Spark Desktop - hook_utils Python SDK shim (SDK 1.5.0).

exteraGram plugins use ``hook_utils.hook_method``, ``hook_all_methods``,
``hook_all_constructors``, ``find_class``, ``get_private_field``, and
``get_static_private_field`` for Android JVM / Xposed hooks. Those cannot run
on Desktop: every UI hook is a no-op that returns an :class:`Unhook` handle
(or list of handles) and logs the fixed warning
``"Skipped Android JVM UI hook on Desktop"``.
"""

from __future__ import annotations

import sys as _sys
import types as _types

WARNING = "Skipped Android JVM UI hook on Desktop"

_non_ui_hooks = {}
_shim_log = []


class MethodHook:
    """Base class for Xposed-style method hook callbacks."""

    def before_hooked_method(self, param):
        pass

    def after_hooked_method(self, param):
        pass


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
    """No-op Android JVM UI hook. Returns an :class:`Unhook` handle."""
    if args:
        target = _target_name(args[0])
    else:
        target = str(kwargs.get("class_name") or kwargs.get("target") or "")
    _log_warning()
    return Unhook(target)


def hook_all_methods(*args, **kwargs):
    """No-op Android JVM hook across overloads. Returns a list of :class:`Unhook`."""
    target = _target_name(args[0]) if args else str(kwargs.get("class_name") or "")
    if len(args) > 1 and isinstance(args[1], str):
        target = f"{target}.{args[1]}" if target else args[1]
    _log_warning()
    return [Unhook(target)]


def hook_all_constructors(*args, **kwargs):
    """No-op Android JVM constructor hook. Returns a list of :class:`Unhook`."""
    target = _target_name(args[0]) if args else str(kwargs.get("class_name") or "")
    _log_warning()
    return [Unhook(target)]


def unhook(handle):
    """Release a previously returned :class:`Unhook` handle."""
    if isinstance(handle, (list, tuple)):
        for item in handle:
            unhook(item)
        return True
    if isinstance(handle, Unhook):
        return handle.unhook()
    return True


def unhook_method(handle):
    """Alias for :func:`unhook`."""
    return unhook(handle)


def find_class(class_name, class_loader=None):
    """Return a shim class for ``class_name`` without touching a JVM."""
    return _jclass(str(class_name or "java.lang.Object"))


def get_private_field(obj, field_name):
    """Safely read an attribute/field from a shim or Python object."""
    if obj is None:
        return None
    return getattr(obj, str(field_name), None)


def get_static_private_field(cls, field_name):
    """Safely read a static attribute/field from a shim or Python class."""
    if cls is None:
        return None
    return getattr(cls, str(field_name), None)


def set_private_field(obj, field_name, value):
    """Safely write an attribute/field on a shim or Python object."""
    if obj is None:
        return False
    try:
        setattr(obj, str(field_name), value)
        return True
    except Exception:
        return False


def register_non_ui_hook(name, callback, *args, **kwargs):
    """Register a NON-UI hook that desktop code may still consult."""
    _non_ui_hooks[name] = callback
    handle = Unhook(name)
    return handle


def get_registered_hooks():
    return dict(_non_ui_hooks)


def get_shim_log():
    return list(_shim_log)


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
        java_pkg.__path__ = []
        _sys.modules["java"] = java_pkg
    java_pkg = _sys.modules["java"]
    if not hasattr(java_pkg, "jclass"):
        java_pkg.jclass = _jclass

    if "java.jclass" not in _sys.modules:
        jclass_mod = _types.ModuleType("java.jclass")
        jclass_mod.jclass = _jclass
        jclass_mod.JClass = _JClassPlaceholder
        jclass_mod.__all__ = ["jclass", "JClass"]
        _sys.modules["java.jclass"] = jclass_mod
        java_pkg.jclass_mod = jclass_mod


_install_java_shim()

__all__ = [
    "WARNING",
    "MethodHook",
    "Unhook",
    "hook_method",
    "hook_all_methods",
    "hook_all_constructors",
    "unhook",
    "unhook_method",
    "find_class",
    "get_private_field",
    "get_static_private_field",
    "set_private_field",
    "register_non_ui_hook",
    "get_registered_hooks",
    "get_shim_log",
    "jclass",
    "JClass",
]

jclass = _jclass
JClass = _JClassPlaceholder
