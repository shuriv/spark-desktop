"""Spark Desktop - ``ui`` settings package (SDK 1.4.3.10).

Re-exports the Python-side settings descriptors from :mod:`ui.settings` so a
plugin can simply do::

    from ui.settings import Switch
    # or
    from ui import Switch, Header

The C++ ``Spark::Ui::PluginSettingsBox`` consumes ``descriptor.to_dict()`` to
build the corresponding ``Ui::VerticalLayout`` rows. ``DESKTOP_SHIM`` marks
this as the desktop implementation of the exteraGram UI settings API.
"""

from __future__ import annotations

from .settings import (
    SettingDescriptor,
    Header,
    Switch,
    Input,
    Selector,
    Divider,
    Text,
)

DESKTOP_SHIM = True

__all__ = [
    "SettingDescriptor",
    "Header",
    "Switch",
    "Input",
    "Selector",
    "Divider",
    "Text",
    "DESKTOP_SHIM",
]
