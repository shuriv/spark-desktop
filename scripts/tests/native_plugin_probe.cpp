#include "spark/plugins/spark_plugin_engine.h"
#include "spark/plugins/spark_python_modules.h"
#include "spark/spark_settings.h"
#include "spark/storage/spark_database.h"

#include <QtCore/QJsonArray>
#include <QtCore/QCoreApplication>
#include <QtCore/QDir>
#include <QtCore/QElapsedTimer>
#include <QtCore/QFile>
#include <QtCore/QThread>

#include <algorithm>
#include <functional>
#include <iostream>
#include <stdexcept>

namespace {

constexpr char kOwnerPlugin[] = R"PY(
__id__ = "spark-fixture-owner"
__name__ = "Spark synthetic owner"
__sdk_version__ = "1.4.3.10"
__app_version__ = "12.5.1"
__description__ = "Synthetic lifecycle fixture; no network or real messages"
__author__ = "Spark"
__category__ = "tools"
from base_plugin import BasePlugin, MenuItemData, MenuItemType
from client_utils import get_current_account, get_current_peer
import math
from ui.settings import Header, Switch, Input, Selector

class OwnerPlugin(BasePlugin):
    def create_settings(self):
        return [Header("Synthetic settings"), Switch("flag", False, label="Flag"),
            Input("label", "fixture", label="Label", max_length=32),
            Selector("mode", [(1, "One"), (2, "Two")], default=1)]

    def on_plugin_load(self):
        self.set_setting("loaded_account", get_current_account())
        self.set_setting("message_count", 0)
        self.set_setting("event_account", -1)
        self.set_setting("unload_account", -1)
        self.set_setting("mismatch", False)
        self.set_setting("portable_stdlib", math.isfinite(1.0))
        self.add_menu_item(MenuItemData(MenuItemType.MESSAGE_CONTEXT_MENU,
            "Synthetic menu", self.menu, item_id="fixture-menu"))

    def menu(self, context):
        self.set_setting("menu_account", get_current_account())
        self.set_setting("menu_peer", get_current_peer())

    def on_spark_message(self, message):
        account = get_current_account()
        peer = get_current_peer()
        mismatch = str(account) != str(message["account_id"]) or str(peer) != str(message["peer_id"])
        self.set_setting("mismatch", mismatch)
        self.set_setting("message_account", account)
        self.set_setting("message_peer", peer)
        self.set_setting("message_count", self.get_setting("message_count", 0) + 1)

    def on_app_event(self, event):
        self.set_setting("event_account", get_current_account())
        self.set_setting("event_kind", int(event))

    def on_plugin_unload(self):
        self.set_setting("unload_account", get_current_account())
)PY";

constexpr char kBrokenPlugin[] = R"PY(
__id__ = "spark-fixture-broken"
__name__ = "Spark synthetic failed load"
__sdk_version__ = "1.4.3.10"
__category__ = "tools"
from base_plugin import BasePlugin, MenuItemData, MenuItemType

class BrokenPlugin(BasePlugin):
    def on_plugin_load(self):
        self.add_menu_item(MenuItemData(MenuItemType.MESSAGE_CONTEXT_MENU,
            "Failed activation menu", lambda context: None, item_id="broken-menu"))
        raise RuntimeError("synthetic activation failure")
)PY";

void Check(bool passed, const char *name) {
	if (!passed) { throw std::runtime_error(name); }
	std::cout << "PASS " << name << std::endl;
}

bool Until(const std::function<bool()> &ready, int timeout = 15000) {
	QElapsedTimer timer;
	timer.start();
	while (!ready() && timer.elapsed() < timeout) {
		QCoreApplication::processEvents();
		QThread::msleep(5);
	}
	QCoreApplication::processEvents();
	return ready();
}

void Save(const QString &path, const char *source) {
	QFile file(path);
	Check(!file.exists() && file.open(QIODevice::WriteOnly), "fixture_created_without_overwrite");
	const auto text = QByteArray(source);
	Check(file.write(text) == text.size(), "synthetic_plugin_fixture_written");
}

QString Setting(const char *key, const QString &fallback = {}) {
	return Spark::Storage::pluginSetting(Spark::Plugins::accountPluginKey(101, QStringLiteral("spark-fixture-owner")), QString::fromLatin1(key), fallback);
}

void Barrier() {
	auto done = false;
	Spark::Plugins::PythonEngine::instance().requestDiscover([&](QVector<Spark::PluginMeta>) { done = true; });
	Check(Until([&] { return done; }), "python_worker_barrier_completed");
}

bool HasMenu(const QString &id) {
	const auto menus = Spark::Plugins::registeredMenuItems();
	return std::any_of(menus.begin(), menus.end(), [&](const auto &menu) { return menu.pluginId == id; });
}

}

int main(int argc, char **argv) {
	if (argc != 3) { return 2; }
	const auto runtime = QDir(QString::fromLocal8Bit(argv[1])).absolutePath();
	const auto profile = QDir(QString::fromLocal8Bit(argv[2])).absolutePath();
	if (QFile::exists(profile)) { return 2; }
	qputenv("SPARK_PROFILE_DIR", profile.toUtf8());
	qputenv("PYTHONHOME", "synthetic-invalid-home-ignored-by-isolated-config");
	qputenv("PYTHONPATH", "synthetic-invalid-path-ignored-by-isolated-config");
	QCoreApplication app(argc, argv);
	app.setApplicationName(QStringLiteral("SparkNativePluginProbe"));
	auto &engine = Spark::Plugins::PythonEngine::instance();
	try {
		Spark::SparkSettings::setPythonHome(runtime + QStringLiteral("/python"));
		Spark::SparkSettings::setPluginsDir(profile + QStringLiteral("/fixtures"));
		Check(QDir().mkpath(profile + QStringLiteral("/fixtures")), "isolated_plugin_fixture_directory_created");
		Spark::SparkSettings::setPluginsEnabled(true);
		Spark::StorageQueue::instance().prepareStart();
		Spark::StorageQueue::instance().start();
		Check(Spark::StorageQueue::instance().isMounted(), "plugin_fixture_encrypted_storage_mounted");
		Save(profile + QStringLiteral("/fixtures/owner.plugin"), kOwnerPlugin);
		Save(profile + QStringLiteral("/fixtures/broken.plugin"), kBrokenPlugin);
		engine.accountAttached(101);
		engine.accountAttached(202);
		auto done = false;
		auto started = false;
		engine.requestStart([&](bool ok) { started = ok; done = true; });
		Check(Until([&] { return done; }) && started && engine.running(), "portable_python_starts_without_environment_leakage");
		QVector<Spark::PluginMeta> metas;
		done = false;
		engine.requestDiscover([&](QVector<Spark::PluginMeta> values) { metas = std::move(values); done = true; });
		Check(Until([&] { return done; }) && metas.size() == 2, "plugin_suffix_discovery_without_execution");
		Check(engine.loadedPlugins().isEmpty() && !HasMenu(QStringLiteral("spark-fixture-owner")), "discovery_does_not_activate_plugin_code");
		Spark::PluginMeta owner;
		Spark::PluginMeta broken;
		for (const auto &meta : metas) {
			if (meta.id == QStringLiteral("spark-fixture-owner")) { owner = meta; }
			if (meta.id == QStringLiteral("spark-fixture-broken")) { broken = meta; }
		}
		Check(owner.enabled() && broken.enabled(), "synthetic_metadata_classifies");
		done = false;
		auto loaded = false;
		engine.requestLoad(owner, 101, [&](bool ok) { loaded = ok; done = true; });
		Check(Until([&] { return done; }) && loaded, "source_file_loader_activates_plugin_suffix");
		Check(Setting("loaded_account") == QStringLiteral("101"), "plugin_load_frozen_owner_context");
		Check(Setting("portable_stdlib") == QStringLiteral("true"), "packaged_python_stdlib_is_reachable");
		Check(HasMenu(owner.id), "loaded_plugin_menu_registered");
		const auto menuItems = engine.cachedMenuItems(101);
		Check(menuItems.size() == 1 && engine.cachedMenuItems(202).isEmpty(), "cached_menu_is_owner_scoped");
		QJsonObject menuContext;
		menuContext.insert(QStringLiteral("peer_id"), QStringLiteral("777"));
		done = false;
		engine.requestMenu(menuItems[0], menuContext, [&](bool ok) { loaded = ok; done = true; });
		Check(Until([&] { return done; }) && loaded && Setting("menu_account") == QStringLiteral("101")
			&& Setting("menu_peer") == QStringLiteral("777"), "async_menu_callback_owner_peer_context");
		QJsonObject descriptorResponse;
		done = false;
		engine.requestSettings(owner.id, 101, [&](QJsonObject response) { descriptorResponse = response; done = true; });
		Check(Until([&] { return done; }) && descriptorResponse.value(QStringLiteral("settings")).toArray().size() == 4,
			"real_create_settings_descriptors_exported");
		done = false;
		engine.requestSettingUpdate(owner.id, 101, QStringLiteral("flag"), true, [&](bool ok) { loaded = ok; done = true; });
		Check(Until([&] { return done; }) && loaded && Setting("flag") == QStringLiteral("true"), "typed_async_setting_persists");
		done = false;
		engine.requestSettingUpdate(owner.id, 202, QStringLiteral("flag"), false, [&](bool ok) { loaded = ok; done = true; });
		Check(Until([&] { return done; }) && !loaded && Setting("flag") == QStringLiteral("true"), "foreign_account_setting_update_rejected");
		Check(Spark::Storage::pluginSetting(Spark::Plugins::accountPluginKey(202, owner.id), QStringLiteral("flag")).isEmpty(),
			"plugin_settings_namespace_is_account_isolated");
		done = false;
		engine.requestSettingUpdate(owner.id, 101, QStringLiteral("flag"), QStringLiteral("not-a-bool"), [&](bool ok) { loaded = ok; done = true; });
		Check(Until([&] { return done; }) && !loaded, "invalid_setting_type_rejected");
		done = false;
		engine.requestUnload(owner.id, 202, [&](bool ok) { loaded = ok; done = true; });
		Check(Until([&] { return done; }) && !loaded && engine.loadedPlugins().size() == 1, "foreign_account_cannot_unload_owner_plugin");
		Spark::MessageSnapshot message;
		message.accountId = 101; message.peerId = 777; message.msgId = 1;
		message.textPlain = QStringLiteral("synthetic local message");
		engine.notifyMessage(message);
		Barrier();
		Check(Setting("message_count") == QStringLiteral("1") && Setting("message_account") == QStringLiteral("101")
			&& Setting("message_peer") == QStringLiteral("777") && Setting("mismatch") == QStringLiteral("false"), "message_callback_owner_peer_context");
		message.accountId = 202;
		engine.notifyMessage(message);
		Barrier();
		Check(Setting("message_count") == QStringLiteral("1"), "foreign_account_message_is_not_dispatched");
		engine.dispatchAppEvent(Spark::Plugins::kAppPause);
		Barrier();
		Check(Setting("event_kind") == QStringLiteral("2") && Setting("event_account") == QStringLiteral("101"), "app_event_uses_loaded_owner_context");
		done = false;
		engine.requestUnload(owner.id, 101, [&](bool ok) { Check(ok, "owner_disable_accepted"); done = true; });
		Check(Until([&] { return done; }) && engine.loadedPlugins().isEmpty(), "async_unload_removes_instance");
		Check(Setting("unload_account") == QStringLiteral("101"), "unload_uses_loaded_owner_context");
		Check(!HasMenu(owner.id), "unload_cleans_custom_menu_handles");
		done = false;
		engine.requestMenu(menuItems[0], menuContext, [&](bool ok) { loaded = ok; done = true; });
		Check(Until([&] { return done; }) && !loaded, "stale_cached_menu_handle_rejected_after_unload");
		Check(Spark::Storage::pluginSetting(Spark::Plugins::accountPluginKey(101, owner.id), QStringLiteral("enabled")) == QStringLiteral("false"), "disabled_preference_persists");
		done = false;
		engine.requestLoad(broken, 101, [&](bool ok) { loaded = ok; done = true; });
		Check(Until([&] { return done; }) && !loaded && engine.loadedPlugins().isEmpty(), "failed_load_is_not_enabled");
		Check(!HasMenu(broken.id), "failed_load_does_not_leak_menu_callbacks");
		done = false;
		engine.requestLoad(owner, 101, [&](bool ok) { loaded = ok; done = true; });
		Check(Until([&] { return done; }) && loaded, "plugin_reloads_after_unload");
		engine.accountDetached(101);
		Barrier();
		Check(engine.loadedPlugins().isEmpty() && !HasMenu(owner.id), "account_detach_removes_instance_and_handles");
		done = false;
		engine.requestLoad(owner, 101, [&](bool ok) { loaded = ok; done = true; });
		Check(Until([&] { return done; }) && !loaded, "detached_owner_cannot_activate");
		engine.stop();
		Check(!engine.running(), "python_shutdown_on_owning_thread");
		engine.accountAttached(101);
		done = false;
		engine.requestStart([&](bool ok) { started = ok; done = true; });
		Check(Until([&] { return done; }) && started, "python_runtime_restarts_safely");
		done = false;
		engine.requestLoad(owner, 101, [&](bool ok) { loaded = ok; done = true; });
		Check(Until([&] { return done; }) && loaded, "plugin_loads_after_runtime_restart");
		engine.unloadAll();
		Check(engine.loadedPlugins().isEmpty() && !HasMenu(owner.id), "unload_all_cleans_registry_handles");
		engine.stop();
		Spark::StorageQueue::instance().stop();
		std::cout << "NATIVE_PLUGIN_PROBE_PASS no_real_accounts no_network no_pip" << std::endl;
		return 0;
	} catch (const std::exception &error) {
		std::cerr << "NATIVE_PLUGIN_PROBE_FAIL " << error.what() << std::endl;
		engine.stop();
		Spark::StorageQueue::instance().stop();
		return 1;
	}
}
