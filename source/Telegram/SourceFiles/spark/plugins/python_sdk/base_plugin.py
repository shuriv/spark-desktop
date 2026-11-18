"""Spark Desktop - exteraGram Plugin Class API (SDK 1.5.0).

Dual-mode bridge:
  * Embedded app: re-exports the native pybind11 ``_spark_native_base_plugin``
    module and subclasses its ``BasePlugin`` so settings, menus, and hooks go
    through Spark::Storage and PythonEngine.
  * Standalone / tooling: complete pure-Python fallback.
"""

from __future__ import annotations

import inspect as _inspect
import json as _json
import sys as _sys
from enum import IntEnum

SPARK_APP_VERSION = "13.1.5"
SPARK_SDK_VERSION = "1.5.0"

_native = _sys.modules.get("_spark_native_base_plugin")
if _native is None:
    try:
        import _spark_native_base_plugin as _native  # type: ignore
    except Exception:
        _native = None

__spark_native__ = bool(_native is not None and hasattr(_native, "BasePlugin"))


def _invoke_hook_callable(fn, cur, extra, account_id, tl_name):
    """Invoke a 1-arg ``(cur)``, 2-arg ``(account, cur)``, 3-arg
    ``(name, account, cur)`` or ``*extra`` hook callable without TypeError."""
    try:
        sig = _inspect.signature(fn)
        params = list(sig.parameters.values())
        has_var = any(p.kind == _inspect.Parameter.VAR_POSITIONAL for p in params)
        pos = [
            p for p in params
            if p.kind in (
                _inspect.Parameter.POSITIONAL_ONLY,
                _inspect.Parameter.POSITIONAL_OR_KEYWORD,
            )
        ]
    except (ValueError, TypeError):
        return fn(cur, *extra)

    if has_var:
        return fn(cur, *extra)
    count = len(pos)
    if count == 0:
        return fn()
    if count == 1:
        return fn(cur)
    if count == 2:
        return fn(account_id, cur)
    if count == 3:
        return fn(tl_name, account_id, cur)
    return fn(cur, *extra)


if __spark_native__:
    HookStrategy = _native.HookStrategy
    HookResult = _native.HookResult
    AppEvent = _native.AppEvent
    MenuItemType = _native.MenuItemType
    MenuItemData = _native.MenuItemData
    MethodHook = getattr(_native, "MethodHook", None)
    if MethodHook is None:
        from hook_utils import MethodHook  # type: ignore

    class BasePlugin(_native.BasePlugin):
        """Thin subclass bridge onto the native C++ BasePlugin."""

        __module__ = __name__

    _menu_registry = _native._menu_registry

else:
    class HookStrategy(IntEnum):
        DEFAULT = 0
        CANCEL = 1
        MODIFY = 2
        MODIFY_FINAL = 3

    class AppEvent(IntEnum):
        START = 0
        STOP = 1
        PAUSE = 2
        RESUME = 3

    class MenuItemType(IntEnum):
        MESSAGE_CONTEXT_MENU = 0
        DRAWER_MENU = 1
        MAIN_MENU = 2
        CHAT_ACTION_MENU = 3
        PROFILE_ACTION_MENU = 4

    _MENU_TYPE_NAMES = {
        int(MenuItemType.MESSAGE_CONTEXT_MENU): "MESSAGE_CONTEXT_MENU",
        int(MenuItemType.DRAWER_MENU): "DRAWER_MENU",
        int(MenuItemType.MAIN_MENU): "MAIN_MENU",
        int(MenuItemType.CHAT_ACTION_MENU): "CHAT_ACTION_MENU",
        int(MenuItemType.PROFILE_ACTION_MENU): "PROFILE_ACTION_MENU",
    }

    def _menu_type_name(value):
        return _MENU_TYPE_NAMES.get(int(value), "MAIN_MENU")

    class MethodHook:
        """Base class for Xposed-style method hook callbacks."""

        def before_hooked_method(self, param):
            pass

        def after_hooked_method(self, param):
            pass

    class HookResult:
        """Result of a hook callback."""

        __slots__ = ("strategy", "request", "response", "update",
            "updates", "params")

        def __init__(self, strategy=HookStrategy.DEFAULT, request=None,
                response=None, update=None, updates=None, params=None):
            self.strategy = strategy
            self.request = request
            self.response = response
            self.update = update
            self.updates = updates
            self.params = params

        def __repr__(self):
            return ("HookResult(strategy=%r, request=%r, response=%r, "
                "update=%r, updates=%r, params=%r)" % (self.strategy,
                self.request, self.response, self.update, self.updates,
                self.params))

    class MenuItemData:
        """Descriptor for a plugin-contributed menu entry."""

        __slots__ = ("menu_type", "text", "on_click", "item_id", "icon",
            "subtext", "condition", "priority")

        def __init__(self, menu_type, text, on_click, item_id=None,
                icon=None, subtext=None, condition=None, priority=0):
            self.menu_type = menu_type
            self.text = text
            self.on_click = on_click
            self.item_id = item_id
            self.icon = icon
            self.subtext = subtext
            self.condition = condition
            self.priority = priority

        def __repr__(self):
            return "MenuItemData(menu_type=%r, text=%r, priority=%r)" % (
                self.menu_type, self.text, self.priority)

    _menu_registry = {}
    _next_handle = [1]

    def _register_menu_item(plugin_id, menu_type, text, item_id, icon,
            subtext, priority, callback):
        handle = _next_handle[0]
        _next_handle[0] += 1
        _menu_registry[handle] = {
            "plugin_id": plugin_id,
            "menu_type": _menu_type_name(menu_type),
            "text": text,
            "item_id": item_id,
            "icon": icon,
            "subtext": subtext,
            "priority": priority,
            "callback": callback,
            "handle": handle,
        }
        return handle

    def _remove_menu_item(plugin_id, item_id):
        for handle, entry in list(_menu_registry.items()):
            if entry["plugin_id"] == plugin_id and entry["item_id"] == item_id:
                del _menu_registry[handle]

    class SettingsBackend:
        """In-memory JSON settings backend used by the standalone fallback."""

        def __init__(self):
            self._store = {}
            self._log = []

        def get(self, plugin_id, key, fallback_json):
            self._log.append(("get", plugin_id, key))
            return self._store.get((plugin_id, key), fallback_json)

        def set(self, plugin_id, key, value_json):
            self._log.append(("set", plugin_id, key))
            self._store[(plugin_id, key)] = value_json
            return True

        def keys(self, plugin_id):
            return [k for (pid, k) in self._store if pid == plugin_id]

    _settings_backend = SettingsBackend()

    def _apply_hook_result(result, field_name, cur):
        """Return (strategy, new_value, cancel) for one HookResult."""
        if result is None:
            return (HookStrategy.DEFAULT, cur, False)
        raw = getattr(result, "strategy", HookStrategy.DEFAULT)
        try:
            strategy = HookStrategy(int(raw))
        except (ValueError, TypeError):
            strategy = HookStrategy.DEFAULT
        if strategy == HookStrategy.CANCEL:
            return (strategy, cur, True)
        if strategy in (HookStrategy.MODIFY, HookStrategy.MODIFY_FINAL):
            value = getattr(result, field_name, None)
            if value is not None:
                cur = value
            return (strategy, cur, False)
        return (HookStrategy.DEFAULT, cur, False)

    class BasePlugin:
        """Base class every Spark Desktop plugin subclasses."""

        def __init__(self, **metadata):
            self._spark_plugin_id = metadata.pop("plugin_id", "")
            self._spark_account_id = 0
            self._spark_hooks = {}
            self._spark_disabled_hooks = set()
            self._spark_settings_cache = {}
            self._spark_menus = []
            self.__id__ = metadata.pop("__id__", "")
            self.__name__ = metadata.pop("__name__", "")
            self.__description__ = metadata.pop("__description__", "")
            self.__author__ = metadata.pop("__author__", "")
            self.__version__ = metadata.pop("__version__", "1.0")
            self.__icon__ = metadata.pop("__icon__", "")
            self.__app_version__ = metadata.pop("__app_version__", "")
            self.__sdk_version__ = metadata.pop("__sdk_version__", "")
            self.__category__ = metadata.pop("__category__", "tools")
            self.__requirements__ = metadata.pop("__requirements__", [])
            if not self._spark_plugin_id:
                self._spark_plugin_id = self.__id__

        # ---- lifecycle ----------------------------------------------------
        def on_plugin_load(self):
            pass

        def on_plugin_unload(self):
            pass

        def on_app_event(self, event):
            pass

        def create_settings(self):
            pass

        def log(self, message):
            try:
                from client_utils import log as _clog
                _clog(message, plugin_id=self._spark_plugin_id or "plugin")
            except Exception:
                pass

        # ---- settings -----------------------------------------------------
        def get_setting(self, key, default=None):
            raw = _settings_backend.get(self._spark_plugin_id, str(key),
                _json.dumps(default))
            if raw is None or raw == "":
                return default
            try:
                value = _json.loads(raw)
            except (ValueError, TypeError):
                return default
            self._spark_settings_cache[str(key)] = value
            return value

        def set_setting(self, key, value):
            self._spark_settings_cache[str(key)] = value
            _settings_backend.set(self._spark_plugin_id, str(key),
                _json.dumps(value))
            return True

        def export_settings(self):
            return dict(self._spark_settings_cache)

        def import_settings(self, data):
            if not isinstance(data, dict):
                return False
            for key, value in data.items():
                self.set_setting(key, value)
            return True

        # ---- menus --------------------------------------------------------
        def add_menu_item(self, data):
            handle = _register_menu_item(
                self._spark_plugin_id,
                int(data.menu_type),
                str(data.text),
                "" if data.item_id is None else str(data.item_id),
                "" if data.icon is None else str(data.icon),
                "" if data.subtext is None else str(data.subtext),
                int(data.priority),
                data.on_click)
            self._spark_menus.append(handle)
            return handle

        def remove_menu_item(self, item_id):
            _remove_menu_item(self._spark_plugin_id, str(item_id))
            return True

        # ---- hook registration --------------------------------------------
        def add_hook(self, name, match_substring=False, priority=0):
            self._spark_disabled_hooks.discard(name)
            if callable(match_substring):
                cb = match_substring
                self._spark_hooks.setdefault(name, []).append(
                    (int(priority), False, cb))
                return cb

            def decorator(callback):
                self._spark_hooks.setdefault(name, []).append(
                    (int(priority), bool(match_substring), callback))
                return callback
            return decorator

        def add_on_send_message_hook(self, priority=0):
            self._spark_disabled_hooks.discard("on_send_message_hook")
            if callable(priority):
                return self.add_hook("on_send_message_hook", priority, 0)
            return self.add_hook("on_send_message_hook",
                match_substring=False, priority=priority)

        def remove_on_send_message_hook(self):
            self._spark_hooks.pop("on_send_message_hook", None)
            self._spark_disabled_hooks.add("on_send_message_hook")
            return True

        # ---- overridable hook methods -------------------------------------
        def pre_request_hook(self, request, *extra):
            return None

        def post_request_hook(self, response, *extra):
            return None

        def on_update_hook(self, update, *extra):
            return None

        def on_updates_hook(self, updates, *extra):
            return None

        def on_send_message_hook(self, params, *extra):
            return None

        # ---- internal dispatcher used by the C++ PythonEngine --------------
        def _spark_dispatch(self, hook_name, field_name, payload, extra=()):
            cur = payload
            cancel = False
            final_strategy = HookStrategy.DEFAULT
            account_id = getattr(self, "_spark_account_id", 0)
            tl_name = getattr(cur, "_tl_name", "") or ""
            matched = []
            for key, entries in self._spark_hooks.items():
                for (priority, match_substring, callback) in entries:
                    if match_substring:
                        is_match = (key == hook_name) or (key in hook_name)
                    else:
                        is_match = (key == hook_name)
                    if is_match:
                        matched.append((priority, callback))
            matched.sort(key=lambda item: -item[0])
            for (priority, callback) in matched:
                result = _invoke_hook_callable(
                    callback, cur, extra, account_id, tl_name)
                strategy, cur, did_cancel = _apply_hook_result(
                    result, field_name, cur)
                cancel = cancel or did_cancel
                if strategy != HookStrategy.DEFAULT:
                    final_strategy = strategy
                if strategy == HookStrategy.MODIFY_FINAL:
                    break
            if hook_name not in self._spark_disabled_hooks:
                override = getattr(type(self), hook_name, None)
                base_impl = getattr(BasePlugin, hook_name, None)
                if (override is not None and override is not base_impl
                        and callable(override)):
                    bound = getattr(self, hook_name)
                    result = _invoke_hook_callable(
                        bound, cur, extra, account_id, tl_name)
                    strategy, cur, did_cancel = _apply_hook_result(
                        result, field_name, cur)
                    cancel = cancel or did_cancel
                    if strategy != HookStrategy.DEFAULT:
                        final_strategy = strategy
            return (int(final_strategy), cur, bool(cancel))


def registered_menu_items():
    """Return a snapshot of registered menu descriptors (for C++/tooling)."""
    return [dict(entry) for entry in _menu_registry.values()]


__all__ = [
    "HookStrategy",
    "HookResult",
    "AppEvent",
    "MenuItemType",
    "MenuItemData",
    "MethodHook",
    "BasePlugin",
    "registered_menu_items",
    "SPARK_APP_VERSION",
    "SPARK_SDK_VERSION",
    "__spark_native__",
]
