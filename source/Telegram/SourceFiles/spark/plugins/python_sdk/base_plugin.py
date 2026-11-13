"""Spark Desktop - exteraGram Plugin Class API (SDK 1.4.3.10).

This is the Python-side SDK shipped next to the executable (``spark_sdk``) and
added to ``sys.path`` by the embedded runtime. It is intentionally dual-mode:

  * Embedded app: the native C++ ``base_plugin`` module (a pybind11 embedded
    module) is registered under ``_spark_native_base_plugin``; this file
    re-exports its enums/value types and provides a subclass ``BasePlugin``
    bridge onto the native ``BasePlugin`` so settings/menu/hook calls go
    through the real Spark::Storage / C++ menu registry.
  * Standalone / tooling: no native backend is importable, so the complete
    pure-Python fallback below is used. It is fully functional (settings,
    menus, hooks, lifecycle) and can be imported and instantiated with a plain
    ``python`` interpreter for tests and offline plugin development.

Metadata keys follow the exteraGram convention and are validated at module
load time by the C++ PythonEngine AST classifier (without executing the file).
"""

from __future__ import annotations

import json as _json
import sys as _sys
from enum import IntEnum

# SDK / app version constants mirrored from the native side.
SPARK_APP_VERSION = "12.5.1"
SPARK_SDK_VERSION = "1.4.3.10"

# ---------------------------------------------------------------------------
# Dual-mode native backend detection.
# ---------------------------------------------------------------------------
_native = _sys.modules.get("_spark_native_base_plugin")
if _native is None:
    try:
        import _spark_native_base_plugin as _native  # type: ignore
    except Exception:  # pragma: no cover - standalone fallback
        _native = None

__spark_native__ = bool(_native is not None and hasattr(_native, "BasePlugin"))

if __spark_native__:
    # Re-export / subclass bridge onto the native C++ implementation.
    HookStrategy = _native.HookStrategy
    HookResult = _native.HookResult
    AppEvent = _native.AppEvent
    MenuItemType = _native.MenuItemType
    MenuItemData = _native.MenuItemData

    class BasePlugin(_native.BasePlugin):
        """Thin subclass bridge: all behaviour comes from the native class.

        Subclassing (rather than a plain alias) keeps ``isinstance``/``issubclass``
        relationships intact for plugin discovery and lets plugins override any
        lifecycle or hook method exactly as they would against the native type.
        """

        __module__ = __name__
        pass

    # Reuse the native module's registry so C++ registeredMenuItems() sees the
    # exact same objects.
    _menu_registry = _native._menu_registry

else:
    # -----------------------------------------------------------------------
    # Pure-Python fallback (standalone). Fully functional, no native calls.
    # -----------------------------------------------------------------------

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

    class HookResult:
        """Result of a hook callback.

        strategy  - one of :class:`HookStrategy`.
        request   - modified outgoing request (pre_request_hook).
        response  - modified response (post_request_hook).
        update    - modified single update (on_update_hook).
        updates   - modified update list (on_updates_hook).
        params    - modified message/send params (on_send_message_hook).
        """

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

    # handle -> {plugin_id, menu_type, text, item_id, icon, subtext,
    #            priority, callback, handle}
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
        """In-memory JSON settings backend used by the standalone fallback.

        The embedded runtime replaces this transparently with the native
        Spark::Storage-backed implementation; the API (get/set as JSON text)
        is identical so plugin code never branches on the mode.
        """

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
        """Base class every Spark Desktop plugin subclasses.

        Metadata is normally declared at module level (``__id__``, ``__name__``,
        ...). The C++ engine mirrors it onto the instance as dynamic attributes;
        standalone callers may set them directly or pass them to the constructor.
        All lifecycle and hook methods are overridable by the subclass.
        """

        def __init__(self, **metadata):
            self._spark_plugin_id = metadata.pop("plugin_id", "")
            self._spark_hooks = {}        # key -> [(priority, match, cb)]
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

        # ---- settings (via the settings backend) ---------------------------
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
            def decorator(callback):
                self._spark_hooks.setdefault(name, []).append(
                    (int(priority), bool(match_substring), callback))
                return callback
            return decorator

        def add_on_send_message_hook(self, priority=0):
            return self.add_hook("on_send_message_hook",
                match_substring=False, priority=priority)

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
                result = callback(cur, *extra)
                strategy, cur, did_cancel = _apply_hook_result(
                    result, field_name, cur)
                cancel = cancel or did_cancel
                if strategy != HookStrategy.DEFAULT:
                    final_strategy = strategy
                if strategy == HookStrategy.MODIFY_FINAL:
                    break
            override = getattr(type(self), hook_name, None)
            base_impl = getattr(BasePlugin, hook_name, None)
            if (override is not None and override is not base_impl
                    and callable(override)):
                result = override(self, cur, *extra)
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
    "BasePlugin",
    "registered_menu_items",
    "SPARK_APP_VERSION",
    "SPARK_SDK_VERSION",
    "__spark_native__",
]
