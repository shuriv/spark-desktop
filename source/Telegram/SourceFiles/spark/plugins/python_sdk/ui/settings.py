"""Spark Desktop - Python-side settings descriptors (SDK 1.5.0).

Supports both the original Spark descriptor signatures (``label=``,
``description=``, ``options=``) and the full exteraGram descriptor signatures
(``text=``, ``subtext=``, ``items=``, ``icon=``, ``on_change=``, ``on_click=``,
``create_sub_fragment=``, plus ``EditText``, ``Custom``,
``SimpleSettingFactory``).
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

    def __init__(self, text="", **kwargs):
        self.text = self._require_str(
            text, "text", allow_none=False, allow_empty=False)

    def to_dict(self):
        return {"type": "header", "text": self.text}


class Text(SettingDescriptor):
    """A static or clickable text row."""

    kind = "text"

    def __init__(self, text="", icon=None, accent=False, subtext=None,
                 on_click=None, create_sub_fragment=None, on_long_click=None,
                 **kwargs):
        self.text = self._require_str(
            "" if text is None else str(text),
            "text", allow_none=False, allow_empty=True)
        self.icon = self._require_str(icon, "icon")
        self.accent = bool(accent)
        self.subtext = self._require_str(subtext, "subtext")
        self.on_click = on_click
        self.create_sub_fragment = create_sub_fragment
        self.on_long_click = on_long_click

    def to_dict(self):
        out = {"type": "text", "text": self.text}
        if self.subtext is not None:
            out["subtext"] = self.subtext
        if self.icon is not None:
            out["icon"] = self.icon
        return out


class Divider(SettingDescriptor):
    """A horizontal separator (with optional explanatory text)."""

    kind = "divider"

    def __init__(self, text=None, **kwargs):
        self.text = self._require_str(text, "text")

    def to_dict(self):
        if self.text is not None:
            return {"type": "divider", "text": self.text}
        return {"type": "divider"}


class Switch(SettingDescriptor):
    """A boolean on/off setting."""

    kind = "switch"

    def __init__(self, key, default=False, label=None, description=None,
                 icon=None, text=None, subtext=None, on_change=None,
                 link_alias=None, **kwargs):
        self.key = self._require_key(key)
        if not isinstance(default, bool):
            raise TypeError("Switch default must be a bool")
        self.default = default
        resolved_label = label if label is not None else text
        resolved_desc = description if description is not None else subtext
        self.label = self._require_str(resolved_label, "label")
        self.description = self._require_str(resolved_desc, "description")
        self.icon = self._require_str(icon, "icon")
        self.on_change = on_change
        self.link_alias = link_alias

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
                 hint=None, input_type="text", multiline=False,
                 max_length=None, text=None, subtext=None, icon=None,
                 on_change=None, link_alias=None, **kwargs):
        self.key = self._require_key(key)
        self.default = self._require_str(
            "" if default is None else default,
            "default", allow_none=False, allow_empty=True)
        resolved_label = label if label is not None else text
        resolved_placeholder = placeholder if placeholder is not None else subtext
        self.label = self._require_str(resolved_label, "label")
        self.placeholder = self._require_str(resolved_placeholder, "placeholder")
        self.hint = self._require_str(hint, "hint")
        self.icon = self._require_str(icon, "icon")
        self.on_change = on_change
        self.link_alias = link_alias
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


class EditText(Input):
    """exteraGram ``EditText`` descriptor mapped onto :class:`Input`."""

    def __init__(self, key, hint="", default="", multiline=False,
                 max_length=None, text=None, subtext=None, on_change=None,
                 **kwargs):
        resolved_label = text if text is not None else (hint or key)
        super().__init__(
            key=key,
            default=default,
            label=resolved_label,
            placeholder=subtext if subtext is not None else hint,
            hint=hint,
            multiline=multiline,
            max_length=max_length,
            on_change=on_change,
            **kwargs,
        )


class Selector(SettingDescriptor):
    """A single-choice setting from a list of options or ``items``."""

    kind = "selector"

    def __init__(self, key, options=None, default=None, label=None,
                 description=None, items=None, text=None, subtext=None,
                 icon=None, on_change=None, link_alias=None, **kwargs):
        self.key = self._require_key(key)
        raw_options = options if options is not None else items
        if raw_options is None or isinstance(raw_options, (str, bytes)) or not isinstance(
                raw_options, (Sequence, Iterable)):
            raise TypeError("Selector options must be a sequence of values")

        raw_list = list(raw_options)
        if not raw_list:
            raise ValueError("Selector options must not be empty")

        has_pairs = any(
            isinstance(opt, (tuple, list)) and len(opt) == 2 for opt in raw_list
        )
        normalized = []
        if has_pairs:
            for option in raw_list:
                if isinstance(option, (tuple, list)) and len(option) == 2:
                    value, opt_text = option[0], option[1]
                else:
                    value, opt_text = option, str(option)
                if not isinstance(opt_text, str):
                    raise TypeError("Selector option label must be a str")
                normalized.append({"value": value, "label": opt_text})
        elif items is not None and options is None and (
            default is None or (isinstance(default, int) and not isinstance(default, bool))
        ):
            # exteraGram Selector(key=..., items=[...], default=0) uses 0-based indices.
            for idx, option in enumerate(raw_list):
                normalized.append({"value": idx, "label": str(option)})
        else:
            for option in raw_list:
                normalized.append({"value": option, "label": str(option)})

        self.options = normalized
        self._values = [entry["value"] for entry in normalized]
        if default is None:
            default = self._values[0]
        if default not in self._values:
            raise ValueError("Selector default %r is not among the options"
                % (default,))
        self.default = default
        resolved_label = label if label is not None else text
        resolved_desc = description if description is not None else subtext
        self.label = self._require_str(resolved_label, "label")
        self.description = self._require_str(resolved_desc, "description")
        self.icon = self._require_str(icon, "icon")
        self.on_change = on_change
        self.link_alias = link_alias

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


class SimpleSettingFactory:
    """Compatibility stub for exteraGram ``SimpleSettingFactory``."""

    def __init__(self, create_view=None, bind_view=None, is_clickable=False,
                 **kwargs):
        self.create_view = create_view
        self.bind_view = bind_view
        self.is_clickable = bool(is_clickable)
        self.instance = self
        self.java = self


class Custom(SettingDescriptor):
    """Compatibility descriptor for custom Android view settings rows."""

    kind = "custom"

    def __init__(self, factory=None, view=None, on_bind=None, **kwargs):
        self.factory = factory
        self.view = view
        self.on_bind = on_bind

    def to_dict(self):
        return {"type": "custom"}


__all__ = [
    "SettingDescriptor",
    "Header",
    "Switch",
    "Input",
    "EditText",
    "Selector",
    "Divider",
    "Text",
    "Custom",
    "SimpleSettingFactory",
]
