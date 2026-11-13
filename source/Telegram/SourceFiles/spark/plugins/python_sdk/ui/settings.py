"""Spark Desktop - Python-side settings descriptors (SDK 1.4.3.10).

These are the declarative descriptors a plugin returns from
``BasePlugin.create_settings()``. The C++ ``Spark::Ui::PluginSettingsBox`` walks
``to_dict()`` and maps each descriptor onto the corresponding
``Ui::VerticalLayout`` builder (Header -> section title, Switch -> checkbox,
Input -> line edit, Selector -> combo, Divider -> separator, Text -> label).

Every descriptor validates its constructor arguments and current value so a
malformed plugin setting fails fast with a clear error instead of producing a
broken widget. No native/Qt calls are made here.
"""

from __future__ import annotations

from abc import ABC, abstractmethod
from collections.abc import Iterable, Sequence


class SettingDescriptor(ABC):
    """Common base for all settings descriptors."""

    kind = "descriptor"

    @abstractmethod
    def to_dict(self):
        """Serialise this descriptor for the C++ Qt6 settings bridge."""

    def validate(self, value):
        """Return True when ``value`` is acceptable for this descriptor."""
        return True

    @staticmethod
    def _require_key(key):
        if not isinstance(key, str):
            raise TypeError("setting key must be a str")
        if not key:
            raise ValueError("setting key must be non-empty")
        return key

    @staticmethod
    def _require_str(value, field, allow_none=True, allow_empty=True):
        if value is None:
            if allow_none:
                return None
            raise ValueError("%s must not be None" % field)
        if not isinstance(value, str):
            raise TypeError("%s must be a str" % field)
        if not allow_empty and value == "":
            raise ValueError("%s must not be empty" % field)
        return value


class Header(SettingDescriptor):
    """A section header label."""

    kind = "header"

    def __init__(self, text):
        self.text = self._require_str(
            text, "text", allow_none=False, allow_empty=False)

    def to_dict(self):
        return {"type": "header", "text": self.text}


class Text(SettingDescriptor):
    """A static (non-interactive) text label / hint."""

    kind = "text"

    def __init__(self, text):
        self.text = self._require_str(
            text, "text", allow_none=False, allow_empty=True)

    def to_dict(self):
        return {"type": "text", "text": self.text}


class Divider(SettingDescriptor):
    """A horizontal separator."""

    kind = "divider"

    def __init__(self):
        pass

    def to_dict(self):
        return {"type": "divider"}


class Switch(SettingDescriptor):
    """A boolean on/off setting."""

    kind = "switch"

    def __init__(self, key, default=False, label=None, description=None,
            icon=None):
        self.key = self._require_key(key)
        if not isinstance(default, bool):
            raise TypeError("Switch default must be a bool")
        self.default = default
        self.label = self._require_str(label, "label")
        self.description = self._require_str(description, "description")
        self.icon = self._require_str(icon, "icon")

    def validate(self, value):
        return isinstance(value, bool)

    def to_dict(self):
        return {
            "type": "switch",
            "key": self.key,
            "default": self.default,
            "label": self.label,
            "description": self.description,
            "icon": self.icon,
        }


class Input(SettingDescriptor):
    """A free-text string setting."""

    kind = "input"

    _VALID_INPUT_TYPES = ("text", "password", "number", "email")

    def __init__(self, key, default="", label=None, placeholder=None,
            hint=None, input_type="text", multiline=False, max_length=None):
        self.key = self._require_key(key)
        self.default = self._require_str(
            default, "default", allow_none=False, allow_empty=True)
        self.label = self._require_str(label, "label")
        self.placeholder = self._require_str(placeholder, "placeholder")
        self.hint = self._require_str(hint, "hint")
        if not isinstance(input_type, str):
            raise TypeError("Input input_type must be a str")
        if input_type not in self._VALID_INPUT_TYPES:
            raise ValueError("Input input_type must be one of %r"
                % (self._VALID_INPUT_TYPES,))
        self.input_type = input_type
        if not isinstance(multiline, bool):
            raise TypeError("Input multiline must be a bool")
        self.multiline = multiline
        if max_length is not None:
            if not isinstance(max_length, int) or isinstance(max_length, bool):
                raise TypeError("Input max_length must be a positive int")
            if max_length < 1:
                raise ValueError("Input max_length must be >= 1")
        self.max_length = max_length

    def validate(self, value):
        if not isinstance(value, str):
            return False
        if self.max_length is not None and len(value) > self.max_length:
            return False
        return True

    def to_dict(self):
        return {
            "type": "input",
            "key": self.key,
            "default": self.default,
            "label": self.label,
            "placeholder": self.placeholder,
            "hint": self.hint,
            "input_type": self.input_type,
            "multiline": self.multiline,
            "max_length": self.max_length,
        }


class Selector(SettingDescriptor):
    """A single-choice setting from a list of options.

    ``options`` may be a sequence of plain values (str/int) or a sequence of
    ``(value, label)`` pairs. ``default`` must be one of the option values.
    """

    kind = "selector"

    def __init__(self, key, options, default=None, label=None,
            description=None):
        self.key = self._require_key(key)
        if isinstance(options, (str, bytes)) or not isinstance(
                options, (Sequence, Iterable)):
            raise TypeError("Selector options must be a sequence of values")
        normalized = []
        for option in options:
            if isinstance(option, (tuple, list)) and len(option) == 2:
                value, text = option[0], option[1]
            else:
                value, text = option, str(option)
            if not isinstance(text, str):
                raise TypeError("Selector option label must be a str")
            normalized.append({"value": value, "label": text})
        if not normalized:
            raise ValueError("Selector options must not be empty")
        self.options = normalized
        self._values = [entry["value"] for entry in normalized]
        if default is None:
            default = self._values[0]
        if default not in self._values:
            raise ValueError("Selector default %r is not among the options"
                % (default,))
        self.default = default
        self.label = self._require_str(label, "label")
        self.description = self._require_str(description, "description")

    def validate(self, value):
        return value in self._values

    def to_dict(self):
        return {
            "type": "selector",
            "key": self.key,
            "default": self.default,
            "options": [dict(entry) for entry in self.options],
            "label": self.label,
            "description": self.description,
        }


__all__ = [
    "SettingDescriptor",
    "Header",
    "Switch",
    "Input",
    "Selector",
    "Divider",
    "Text",
]
