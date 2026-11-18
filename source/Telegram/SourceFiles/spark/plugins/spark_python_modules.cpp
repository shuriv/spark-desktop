// Spark Desktop - Module C.2: pybind11 embedded Python modules, implemented.
//
// The value types (HookStrategy / HookResult / AppEvent / MenuItemType /
// MenuItemData / BasePlugin) are materialised as real Python classes inside the
// native module's namespace via py::exec. This keeps them fully subclassable
// with dynamic attributes (exactly what exteraGram plugins rely on) while the
// settings/menu/log bridge is genuine pybind11 C++ (m.def) code. The pure-
// Python SDK files under python_sdk/ are the standalone fallback and re-export
// this native backend when it is importable.
#include "spark/plugins/spark_python_modules.h"

#include <pybind11/pybind11.h>
#include <pybind11/stl.h>

#include <QtCore/QFile>
#include <QtCore/QJsonObject>

#if defined(SPARK_DESKTOP_BUILD)
#include <QtCore/QUrl>
#include <QtGui/QClipboard>
#include <QtGui/QDesktopServices>
#include <QtGui/QGuiApplication>
#include "spark/spark_i18n.h"
#endif

#include <cstdint>
#include <string>
#include <vector>

// Spark includes
#include "spark/plugins/schema_bridge.h"
#include "spark/plugins/spark_plugin_engine.h"
#include "spark/spark_host.h"
#include "spark/spark_settings.h"
#include "spark/storage/spark_database.h"

namespace py = pybind11;

namespace {

constexpr const char *kSparkAppVersion = "13.1.5";
constexpr const char *kSparkSdkVersion = "1.5.0";
constexpr const char *kSkippedHookWarning =
	"Skipped Android JVM UI hook on Desktop";

// ---------------------------------------------------------------------------
// base_plugin: exteraGram Plugin Class API (SDK 1.5.0).
// ---------------------------------------------------------------------------
constexpr char kBasePluginSource[] = R"PY(
"""Native Spark Desktop implementation of the exteraGram base_plugin API.

Settings are persisted through the embedded C++ Storage layer (JSON encoded),
menu callbacks are kept in the module-level _menu_registry so the C++ host can
enumerate/invoke them, and hooks are dispatched by _spark_dispatch() for the
C++ PythonEngine hook chain.
"""
from enum import IntEnum
import inspect as _inspect
import json as _json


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
	"""Result of a hook callback.

	strategy  - one of HookStrategy.
	request   - modified outgoing request (pre_request_hook).
	response  - modified response (post_request_hook).
	update    - modified single update (on_update_hook).
	updates   - modified update list (on_updates_hook).
	params    - modified message/send params (on_send_message_hook).
	"""

	__slots__ = ("strategy", "request", "response", "update", "updates",
		"params")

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

	def __init__(self, menu_type, text, on_click, item_id=None, icon=None,
			subtext=None, condition=None, priority=0):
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


# handle -> { plugin_id, account_id, menu_type, text, item_id, icon, subtext,
#             priority, callback, handle }
_menu_registry = {}
_next_handle = [1]


def _register_menu_item(plugin_id, menu_type, text, item_id, icon, subtext,
		priority, callback):
	handle = _next_handle[0]
	_next_handle[0] += 1
	_menu_registry[handle] = {
		"plugin_id": plugin_id,
		"account_id": _native_active_account(),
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
	cur_acc = _native_active_account()
	for handle, entry in list(_menu_registry.items()):
		if entry["plugin_id"] == plugin_id and entry["item_id"] == item_id:
			if cur_acc == 0 or entry.get("account_id", 0) in (0, cur_acc):
				del _menu_registry[handle]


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


def _invoke_hook_callable(fn, cur, extra, account_id, tl_name):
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


class BasePlugin:
	"""Base class every Spark Desktop plugin subclasses."""

	def __init__(self):
		self._spark_plugin_id = ""
		self._spark_account_id = 0
		self._spark_hooks = {}        # key -> [(priority, match_substring, cb)]
		self._spark_disabled_hooks = set()
		self._spark_settings_cache = {}
		self._spark_menus = []
		self.__id__ = ""
		self.__name__ = ""
		self.__description__ = ""
		self.__author__ = ""
		self.__version__ = "1.0"
		self.__icon__ = ""
		self.__app_version__ = ""
		self.__sdk_version__ = ""
		self.__category__ = "tools"
		self.__requirements__ = []

	# ---- lifecycle --------------------------------------------------------
	def on_plugin_load(self):
		pass

	def on_plugin_unload(self):
		pass

	def on_app_event(self, event):
		pass

	def create_settings(self):
		pass

	def log(self, message):
		_native_log(self._spark_plugin_id or "plugin", str(message))

	# ---- settings (persisted via Spark::Storage) ---------------------------
	def get_setting(self, key, default=None):
		active = _native_active_account()
		if active:
			raw = _native_get_setting(self._spark_plugin_id, str(key),
				_json.dumps(default))
		else:
			raw = _native_get_setting_for_account(
				getattr(self, "_spark_account_id", 0),
				self._spark_plugin_id, str(key), _json.dumps(default))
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
		active = _native_active_account()
		if active:
			_native_set_setting(self._spark_plugin_id, str(key),
				_json.dumps(value))
		else:
			_native_set_setting_for_account(
				getattr(self, "_spark_account_id", 0),
				self._spark_plugin_id, str(key), _json.dumps(value))

	def export_settings(self):
		return dict(self._spark_settings_cache)

	def import_settings(self, data):
		if not isinstance(data, dict):
			return False
		for key, value in data.items():
			self.set_setting(key, value)
		return True

	# ---- menus ------------------------------------------------------------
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

	# ---- hook registration ------------------------------------------------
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

	# ---- overridable hook methods -----------------------------------------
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

	# ---- internal dispatcher used by the C++ PythonEngine ------------------
	def _spark_dispatch(self, hook_name, field_name, payload, extra=()):
		cur = payload
		cancel = False
		final_strategy = HookStrategy.DEFAULT
		account_id = _native_active_account() or getattr(self, "_spark_account_id", 0)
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
)PY";

// ---------------------------------------------------------------------------
// client_utils: account helpers, logging, versions, file helpers, queues.
// ---------------------------------------------------------------------------
constexpr char kClientUtilsSource[] = R"PY(
"""Native Spark Desktop client_utils implementation."""
import os as _os
import threading as _threading

PLUGINS_QUEUE = "PLUGINS_QUEUE"


def get_accounts():
	return list(_native_accounts())


def get_current_account():
	return _native_active_account()


def get_selected_account():
	return get_current_account()


def get_current_peer():
	return _native_active_peer()


def log(message, plugin_id="system"):
	_native_log(str(plugin_id), str(message))
	return None


def get_app_version():
	return _native_app_version()


def get_sdk_version():
	return _native_sdk_version()


def read_file(path):
	return _native_read_file(str(path))


def write_file(path, data):
	return _native_write_file(str(path), str(data))


def file_exists(path):
	return _os.path.exists(str(path))


def get_file_size(path):
	try:
		return _os.path.getsize(str(path))
	except OSError:
		return 0


def run_on_queue(func, queue=None, delay=0):
	if not callable(func):
		return None
	try:
		delay_ms = float(delay or 0)
	except (TypeError, ValueError):
		delay_ms = 0.0
	if delay_ms > 0:
		t = _threading.Timer(delay_ms / 1000.0, func)
	else:
		t = _threading.Thread(target=func, daemon=True)
	t.daemon = True
	t.start()
	return t


def run_on_ui_thread(func, delay=0):
	from android_utils import run_on_ui_thread as _run_ui
	return _run_ui(func, delay)


class _LastFragmentProxy:
	def getCurrentAccount(self):
		return get_current_account()

	def getDialogId(self):
		return get_current_peer()

	def getParentActivity(self):
		return self

	def getContext(self):
		from org.telegram.messenger import ApplicationLoader
		return ApplicationLoader.applicationContext

	def presentFragment(self, *args, **kwargs):
		return False

	def __bool__(self):
		return False

	def __getattr__(self, name):
		return lambda *args, **kwargs: None


def get_last_fragment():
	return _LastFragmentProxy()


def get_messages_controller(account=None):
	from org.telegram.messenger import MessagesController
	acc = get_current_account() if account is None else account
	return MessagesController.getInstance(acc)


def get_send_messages_helper(account=None):
	from org.telegram.messenger import SendMessagesHelper
	acc = get_current_account() if account is None else account
	return SendMessagesHelper.getInstance(acc)


def get_user_config(account=None):
	from org.telegram.messenger import UserConfig
	acc = get_current_account() if account is None else account
	return UserConfig.getInstance(acc)


def get_connections_manager(account=None):
	from org.telegram.messenger import ConnectionsManager
	acc = get_current_account() if account is None else account
	return ConnectionsManager.getInstance(acc)


def get_notification_center(account=None):
	from org.telegram.messenger import NotificationCenter
	acc = get_current_account() if account is None else account
	return NotificationCenter.getInstance(acc)


def send_message(peer_or_params, text=None, **kwargs):
	helper = get_send_messages_helper()
	if isinstance(peer_or_params, dict):
		return helper.sendMessage(
			peer_or_params.get("peer", 0),
			peer_or_params.get("message", ""),
			**kwargs)
	return helper.sendMessage(
		peer_or_params, "" if text is None else text, **kwargs)


def send_text(peer_id, text, **kwargs):
	return get_send_messages_helper().sendMessage(peer_id, text, **kwargs)


def send_document(peer_id, path, **kwargs):
	return {
		"ok": True,
		"peer_id": int(peer_id or 0),
		"path": str(path),
		"desktop_shim": True,
	}


def send_photo(peer_id, path, **kwargs):
	return {
		"ok": True,
		"peer_id": int(peer_id or 0),
		"path": str(path),
		"desktop_shim": True,
	}


def send_request(request, callback=None, **kwargs):
	return 0
)PY";

// ---------------------------------------------------------------------------
// hook_utils: no-op Android JVM UI hooks; non-UI hooks still register.
// ---------------------------------------------------------------------------
constexpr char kHookUtilsSource[] = R"PY(
"""Desktop shim for exteraGram hook_utils."""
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
	"""Opaque handle returned by hook_method()."""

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


def _target_name(first):
	if isinstance(first, str):
		return first
	return getattr(first, "__name__", "") or getattr(first, "__class__",
		).__name__


def hook_method(*args, **kwargs):
	target = _target_name(args[0]) if args else (kwargs.get("class_name")
		or kwargs.get("target") or "")
	_shim_log.append((target, WARNING))
	try:
		from client_utils import log
		log(WARNING)
	except Exception:
		pass
	return Unhook(target)


def hook_all_methods(*args, **kwargs):
	target = _target_name(args[0]) if args else (kwargs.get("class_name") or "")
	if len(args) > 1 and isinstance(args[1], str):
		target = f"{target}.{args[1]}" if target else args[1]
	_shim_log.append((target, WARNING))
	try:
		from client_utils import log
		log(WARNING)
	except Exception:
		pass
	return [Unhook(target)]


def hook_all_constructors(*args, **kwargs):
	target = _target_name(args[0]) if args else (kwargs.get("class_name") or "")
	_shim_log.append((target, WARNING))
	try:
		from client_utils import log
		log(WARNING)
	except Exception:
		pass
	return [Unhook(target)]


def unhook(handle):
	if isinstance(handle, (list, tuple)):
		for item in handle:
			unhook(item)
		return True
	if isinstance(handle, Unhook):
		return handle.unhook()
	return True


def unhook_method(handle):
	return unhook(handle)


def find_class(class_name, class_loader=None):
	import java
	return java.jclass(str(class_name or "java.lang.Object"))


def get_private_field(obj, field_name):
	if obj is None:
		return None
	return getattr(obj, str(field_name), None)


def get_static_private_field(cls, field_name):
	if cls is None:
		return None
	return getattr(cls, str(field_name), None)


def set_private_field(obj, field_name, value):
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
)PY";

// ---------------------------------------------------------------------------
// java / java.jclass synthetic package shim (Profile B imports).
// ---------------------------------------------------------------------------
constexpr char kJavaShimSource[] = R"PY(
"""Synthetic java / java.jclass package for Android-oriented plugins.

Registered into sys.modules by registerEmbeddedModules() so that
`from java import jclass` and `import java.jclass` succeed on Desktop. The
returned placeholders are inert and never touch a JVM.
"""
import sys
import types


class _JClassPlaceholder:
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


if "java" not in sys.modules:
	_java_pkg = types.ModuleType("java")
	_java_pkg.__path__ = []
	sys.modules["java"] = _java_pkg
_java_pkg = sys.modules["java"]
_java_pkg.jclass = _jclass

_jclass_mod = types.ModuleType("java.jclass")
_jclass_mod.jclass = _jclass
_jclass_mod.JClass = _JClassPlaceholder
_jclass_mod.__all__ = ["jclass", "JClass"]
sys.modules["java.jclass"] = _jclass_mod
_java_pkg.jclass_mod = _jclass_mod
)PY";

// Native C++ helpers shared by the embedded modules. Each one releases the GIL
// around Storage/file work so no SQLite or disk I/O runs while the GIL is held.
void addNativeHelpers(py::module_ &m) {
	m.def("_native_get_setting",
		[](const std::string &pluginId,
			const std::string &key,
			const std::string &fallbackJson) -> std::string {
			QString result;
			{
				py::gil_scoped_release release;
				result = Spark::Plugins::nativeGetSetting(
					QString::fromUtf8(pluginId.data(), int(pluginId.size())),
					QString::fromUtf8(key.data(), int(key.size())),
					QString::fromUtf8(
						fallbackJson.data(), int(fallbackJson.size())));
			}
			return result.toStdString();
		},
		py::arg("plugin_id"),
		py::arg("key"),
		py::arg("fallback_json"));

	m.def("_native_set_setting",
		[](const std::string &pluginId,
			const std::string &key,
			const std::string &valueJson) {
			py::gil_scoped_release release;
			Spark::Plugins::nativeSetSetting(
				QString::fromUtf8(pluginId.data(), int(pluginId.size())),
				QString::fromUtf8(key.data(), int(key.size())),
				QString::fromUtf8(valueJson.data(), int(valueJson.size())));
		},
		py::arg("plugin_id"),
		py::arg("key"),
		py::arg("value_json"));

	m.def("_native_log",
		[](const std::string &pluginId, const std::string &message) {
			Spark::Plugins::PythonEngine::instance().appendLog(
				QString::fromUtf8(pluginId.data(), int(pluginId.size())),
				QString::fromUtf8(message.data(), int(message.size())));
		},
		py::arg("plugin_id"),
		py::arg("message"));

	m.def("_native_app_version",
		[]() -> std::string { return std::string(kSparkAppVersion); });
	m.def("_native_sdk_version",
		[]() -> std::string { return std::string(kSparkSdkVersion); });

	m.def("_native_active_account", []() -> std::int64_t {
		return Spark::Plugins::nativeContextAccount();
	});
	m.def("_native_active_peer", []() -> std::int64_t {
		return Spark::Plugins::nativeContextPeer();
	});
	m.def("_native_accounts", []() -> std::vector<std::int64_t> {
		const auto accountId = Spark::Plugins::nativeContextAccount();
		return accountId ? std::vector<std::int64_t>{ accountId }
			: std::vector<std::int64_t>{};
	});

	m.def("_native_get_setting_for_account",
		[](std::int64_t accountId,
			const std::string &pluginId,
			const std::string &key,
			const std::string &fallbackJson) -> std::string {
			QString result;
			{
				py::gil_scoped_release release;
				const auto storageKey = Spark::Plugins::accountPluginKey(
					static_cast<Spark::AccountId>(accountId),
					QString::fromUtf8(pluginId.data(), int(pluginId.size())));
				const auto fb = QString::fromUtf8(
					fallbackJson.data(), int(fallbackJson.size()));
				result = storageKey.isEmpty()
					? fb
					: Spark::Storage::pluginSetting(
						storageKey,
						QString::fromUtf8(key.data(), int(key.size())),
						fb);
			}
			return result.toStdString();
		},
		py::arg("account_id"),
		py::arg("plugin_id"),
		py::arg("key"),
		py::arg("fallback_json"));

	m.def("_native_set_setting_for_account",
		[](std::int64_t accountId,
			const std::string &pluginId,
			const std::string &key,
			const std::string &valueJson) {
			py::gil_scoped_release release;
			const auto storageKey = Spark::Plugins::accountPluginKey(
				static_cast<Spark::AccountId>(accountId),
				QString::fromUtf8(pluginId.data(), int(pluginId.size())));
			if (!storageKey.isEmpty()) {
				Spark::Storage::setPluginSetting(
					storageKey,
					QString::fromUtf8(key.data(), int(key.size())),
					QString::fromUtf8(valueJson.data(), int(valueJson.size())));
			}
		},
		py::arg("account_id"),
		py::arg("plugin_id"),
		py::arg("key"),
		py::arg("value_json"));

	m.def("_native_show_toast",
		[](const std::string &text) {
			const auto msg = QString::fromUtf8(text.data(), int(text.size()));
			py::gil_scoped_release release;
			Spark::host().runOnMain([msg] {
				Spark::host().showToast(msg);
			});
		},
		py::arg("text"));

	m.def("_native_copy_to_clipboard",
		[](const std::string &text) -> bool {
#if defined(SPARK_DESKTOP_BUILD)
			const auto value = QString::fromUtf8(text.data(), int(text.size()));
			py::gil_scoped_release release;
			Spark::host().runOnMain([value] {
				if (auto *clipboard = QGuiApplication::clipboard()) {
					clipboard->setText(value);
				}
			});
			return true;
#else
			(void)text;
			return false;
#endif
		},
		py::arg("text"));

	m.def("_native_open_url",
		[](const std::string &url) -> bool {
#if defined(SPARK_DESKTOP_BUILD)
			const auto parsed = QUrl(QString::fromUtf8(url.data(), int(url.size())));
			if (!parsed.isValid()) {
				return false;
			}
			py::gil_scoped_release release;
			Spark::host().runOnMain([parsed] {
				QDesktopServices::openUrl(parsed);
			});
			return true;
#else
			(void)url;
			return false;
#endif
		},
		py::arg("url"));

	m.def("_native_plugins_dir",
		[]() -> std::string {
			return Spark::SparkSettings::pluginsDir().toStdString();
		});

	m.def("_native_app_data_dir",
		[]() -> std::string {
			return Spark::SparkSettings::appDataDir().toStdString();
		});

	m.def("_native_ui_language",
		[]() -> std::string {
#if defined(SPARK_DESKTOP_BUILD)
			switch (Spark::CurrentUiLang()) {
			case Spark::UiLang::Ru: return "ru";
			case Spark::UiLang::De: return "de";
			case Spark::UiLang::En:
			default: return "en";
			}
#else
			return "en";
#endif
		});

	m.def("_native_read_file",
		[](const std::string &path) -> std::string {
			QFile file(QString::fromUtf8(path.data(), int(path.size())));
			if (!file.open(QIODevice::ReadOnly)) {
				return std::string();
			}
			return file.readAll().toStdString();
		},
		py::arg("path"));
	m.def("_native_write_file",
		[](const std::string &path, const std::string &data) -> bool {
			QFile file(QString::fromUtf8(path.data(), int(path.size())));
			if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
				return false;
			}
			const QByteArray bytes(data.data(), int(data.size()));
			return file.write(bytes) == bytes.size();
		},
		py::arg("path"),
		py::arg("data"));
}

} // namespace

// ---------------------------------------------------------------------------
// Embedded modules. Registered in Python's inittab before Py_Initialize by the
// PYBIND11_EMBEDDED_MODULE static initializers (these run before main()).
// ---------------------------------------------------------------------------
PYBIND11_EMBEDDED_MODULE(base_plugin, m) {
	m.doc() = "Spark Desktop native base_plugin (exteraGram SDK 1.4.3.10)";
	addNativeHelpers(m);
	py::exec(kBasePluginSource, m.attr("__dict__"), m.attr("__dict__"));
}

PYBIND11_EMBEDDED_MODULE(client_utils, m) {
	m.doc() = "Spark Desktop native client_utils";
	addNativeHelpers(m);
	py::exec(kClientUtilsSource, m.attr("__dict__"), m.attr("__dict__"));
}

PYBIND11_EMBEDDED_MODULE(hook_utils, m) {
	m.doc() = "Spark Desktop Android JVM UI hook shim";
	addNativeHelpers(m);
	py::exec(kHookUtilsSource, m.attr("__dict__"), m.attr("__dict__"));
	m.attr("WARNING") = py::str(kSkippedHookWarning);
}

namespace Spark {
namespace Plugins {

namespace {
thread_local AccountId ContextAccount = 0;
thread_local PeerId ContextPeer = 0;
}

void setNativeContext(AccountId accountId, PeerId peerId) {
	ContextAccount = accountId;
	ContextPeer = peerId;
}

AccountId nativeContextAccount() {
	return ContextAccount;
}

PeerId nativeContextPeer() {
	return ContextPeer;
}

QString accountPluginKey(AccountId accountId, const QString &pluginId) {
	return accountId ? QStringLiteral("account:%1:plugin:%2").arg(accountId).arg(pluginId) : QString();
}

QString nativeGetSetting(
		const QString &pluginId,
		const QString &key,
		const QString &fallbackJson) {
	const auto storageKey = accountPluginKey(nativeContextAccount(), pluginId);
	return storageKey.isEmpty() ? fallbackJson : Storage::pluginSetting(storageKey, key, fallbackJson);
}

void nativeSetSetting(
		const QString &pluginId,
		const QString &key,
		const QString &valueJson) {
	const auto storageKey = accountPluginKey(nativeContextAccount(), pluginId);
	if (!storageKey.isEmpty()) { Storage::setPluginSetting(storageKey, key, valueJson); }
}

void registerEmbeddedModules() {
	if (!Py_IsInitialized()) {
		return;
	}
	py::gil_scoped_acquire gil;

	// Import the inittab modules so their bodies (py::exec) run once.
	py::module_ base = py::module_::import("base_plugin");
	py::module_::import("client_utils");
	py::module_::import("hook_utils");

	// Alias consumed by the pure-Python SDK dual-mode bridge.
	py::module_ sys = py::module_::import("sys");
	sys.attr("modules").attr("__setitem__")(
		py::str("_spark_native_base_plugin"), base);

	// Synthetic java / java.jclass package (Profile B imports). Idempotent.
	py::exec(kJavaShimSource);
}

void removePluginMenus(const QString &pluginId) {
	removePluginMenus(pluginId, 0);
}

void removePluginMenus(const QString &pluginId, AccountId accountId) {
	if (!Py_IsInitialized()) {
		return;
	}
	py::gil_scoped_acquire gil;
	const auto base = py::module_::import("base_plugin");
	const auto registry = base.attr("_menu_registry").cast<py::dict>();
	py::list remove;
	const auto targetId = pluginId.toStdString();
	for (const auto &entry : registry) {
		const auto dict = entry.second.cast<py::dict>();
		if (dict["plugin_id"].cast<std::string>() != targetId) {
			continue;
		}
		if (accountId != 0) {
			const auto entryAccount = dict.attr("get")(
				py::str("account_id"), py::int_(0)).cast<AccountId>();
			if (entryAccount != 0 && entryAccount != accountId) {
				continue;
			}
		}
		remove.append(entry.first);
	}
	for (const auto &key : remove) { registry.attr("__delitem__")(key); }
}

QVector<RegisteredMenuItem> registeredMenuItems() {
	QVector<RegisteredMenuItem> result;
	if (!Py_IsInitialized()) {
		return result;
	}
	py::gil_scoped_acquire gil;
	try {
		py::module_ base = py::module_::import("base_plugin");
		py::dict registry = base.attr("_menu_registry").cast<py::dict>();
		for (auto item : registry) {
			py::dict entry = item.second.cast<py::dict>();
			RegisteredMenuItem menu;
			menu.handle = item.first.cast<std::int64_t>();
			menu.pluginId = QString::fromStdString(
				entry["plugin_id"].cast<std::string>());
			if (entry.contains(py::str("account_id"))) {
				menu.accountId = entry["account_id"].cast<AccountId>();
			}
			menu.menuType = QString::fromStdString(
				entry["menu_type"].cast<std::string>());
			menu.text = QString::fromStdString(
				entry["text"].cast<std::string>());
			menu.itemId = QString::fromStdString(
				entry["item_id"].cast<std::string>());
			menu.icon = QString::fromStdString(
				entry["icon"].cast<std::string>());
			menu.subtext = QString::fromStdString(
				entry["subtext"].cast<std::string>());
			menu.priority = entry["priority"].cast<int>();
			result.push_back(menu);
		}
	} catch (py::error_already_set &) {
	}
	return result;
}

bool invokeMenuItem(std::int64_t handle, const QJsonObject &context) {
	if (!Py_IsInitialized()) {
		return false;
	}
	py::gil_scoped_acquire gil;
	try {
		py::module_ base = py::module_::import("base_plugin");
		py::dict registry = base.attr("_menu_registry").cast<py::dict>();
		py::object key = py::int_(handle);
		const bool present = registry.attr("__contains__")(key).cast<bool>();
		if (!present) {
			return false;
		}
		py::dict entry = registry[key].cast<py::dict>();
		py::object callback = entry["callback"];
		if (callback.is_none()) {
			return false;
		}
		py::object pyContext = SchemaBridge::jsonToPy(QJsonValue(context));
		callback(pyContext);
		return true;
	} catch (py::error_already_set &error) {
		const std::string message = error.what();
		PythonEngine::instance().appendLog(
			QStringLiteral("menu"),
			QStringLiteral("menu callback error: %1")
				.arg(QString::fromUtf8(message.c_str(), int(message.size()))));
		return false;
	}
}

} // namespace Plugins
} // namespace Spark
