// Spark Desktop - Module C.2: pybind11 embedded Python modules.
//
// PYBIND11_EMBEDDED_MODULE registers these in Python's inittab at static-init
// time (before Py_Initialize), so `import base_plugin` / `import client_utils`
// / `import hook_utils` resolve to native modules inside the embedded app.
// registerEmbeddedModules() finalises them on the interpreter thread and
// injects the java/jclass + org shims into sys.modules.
#pragma once

#include <pybind11/embed.h>

#include <QtCore/QJsonObject>
#include <QtCore/QString>
#include <QtCore/QVector>

#include <cstdint>

// Spark includes
#include "spark/spark_types.h"

namespace Spark {
namespace Plugins {

// HookStrategy / AppEvent numeric values shared between the native embedded
// module, the pure-Python SDK fallback and the C++ hook dispatcher.
inline constexpr int kHookDefault = 0;
inline constexpr int kHookCancel = 1;
inline constexpr int kHookModify = 2;
inline constexpr int kHookModifyFinal = 3;

inline constexpr int kAppStart = 0;
inline constexpr int kAppStop = 1;
inline constexpr int kAppPause = 2;
inline constexpr int kAppResume = 3;

// Callable on the interpreter thread (GIL held). Idempotent.
void registerEmbeddedModules();
void setNativeContext(AccountId accountId, PeerId peerId);
[[nodiscard]] AccountId nativeContextAccount();
[[nodiscard]] PeerId nativeContextPeer();
void removePluginMenus(const QString &pluginId);
void removePluginMenus(const QString &pluginId, AccountId accountId);
[[nodiscard]] QString accountPluginKey(AccountId accountId, const QString &pluginId);

// A C++-native description of a menu item registered by a plugin. The Python
// callback itself lives in the embedded module's registry (keyed by `handle`)
// so C++ can enumerate and later invoke it without owning a raw Python object.
struct RegisteredMenuItem {
	QString pluginId;
	QString menuType;   // MESSAGE_CONTEXT_MENU / DRAWER_MENU / ...
	QString text;
	QString itemId;
	QString icon;
	QString subtext;
	int priority = 0;
	std::int64_t handle = 0;
	AccountId accountId = 0;
	std::uint64_t generation = 0;
};

// Snapshot of every currently registered menu item (safe from any thread; the
// registry read is done under the GIL internally).
[[nodiscard]] QVector<RegisteredMenuItem> registeredMenuItems();

// Invoke a registered menu callback by handle with a JSON context.
[[nodiscard]] bool invokeMenuItem(
	std::int64_t handle,
	const QJsonObject &context);

// Native settings bridge used by the embedded base_plugin module. Values are
// JSON-encoded strings persisted through Spark::Storage (off the GUI thread,
// under a released GIL). Exposed here for the Python SDK fallback too.
[[nodiscard]] QString nativeGetSetting(
	const QString &pluginId,
	const QString &key,
	const QString &fallbackJson);
void nativeSetSetting(
	const QString &pluginId,
	const QString &key,
	const QString &valueJson);

} // namespace Plugins
} // namespace Spark
