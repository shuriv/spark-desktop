"""Spark Desktop - ``org.telegram`` namespace shim (SDK 1.4.3.10).

Exposes :mod:`org.telegram.messenger` controller shims and installs a lazy
``org.telegram.ui`` module so Android UI imports (``ChatActivity``, ``View``,
...) resolve to inert placeholders. Those UI classes are never invoked on
Desktop - the C++ classifier flags such plugins as ``ANDROID_UI_ONLY`` and the
hook_utils shim no-ops their hooks - but supplying them prevents import errors
for otherwise-healthy Profile B plugins.
"""

from __future__ import annotations

import sys as _sys
import types as _types

DESKTOP_SHIM = True

# Messenger controller shims (UserConfig / MessagesController /
# SendMessagesHelper). Imported eagerly so `from org.telegram.messenger import
# UserConfig` works directly.
from . import messenger as messenger  # noqa: F401


class _UiClassPlaceholder:
    """Inert stand-in for an ``org.telegram.ui.*`` class."""

    def __init__(self, name="org.telegram.ui.View"):
        self.__name__ = name
        self.name = name

    def __call__(self, *args, **kwargs):
        return _UiObjectPlaceholder(self.__name__)

    def __getattr__(self, item):
        return _UiClassPlaceholder(self.__name__ + "." + item)

    def __repr__(self):
        return "<%s (desktop shim)>" % self.__name__


class _UiObjectPlaceholder:
    """Inert stand-in for an ``org.telegram.ui.*`` instance."""

    def __init__(self, class_name=""):
        self.class_name = class_name

    def __getattr__(self, item):
        return _UiObjectPlaceholder(self.class_name)

    def __call__(self, *args, **kwargs):
        return None

    def __repr__(self):
        return "<%s instance (desktop shim)>" % self.class_name


def _ui_module_getattr(name):
    if name.startswith("__"):
        raise AttributeError(name)
    return _UiClassPlaceholder("org.telegram.ui." + name)


def _install_ui_shim():
    qualified = "org.telegram.ui"
    if qualified not in _sys.modules:
        module = _types.ModuleType(qualified)
        module.__path__ = []
        module.DESKTOP_SHIM = True
        module.__getattr__ = _ui_module_getattr  # PEP 562 lazy attribute
        _sys.modules[qualified] = module
    _sys.modules[__name__].ui = _sys.modules[qualified]


_install_ui_shim()

__all__ = [
    "messenger",
    "UserConfig",
    "MessagesController",
    "SendMessagesHelper",
    "DESKTOP_SHIM",
]

# Convenience re-exports of the three controller singletons.
UserConfig = messenger.UserConfig
MessagesController = messenger.MessagesController
SendMessagesHelper = messenger.SendMessagesHelper
