#include "spark/ui/plugin_settings_box.h"

#include "spark/plugins/spark_plugin_engine.h"
#include "spark/spark_host.h"
#include "spark/spark_i18n.h"
#include "spark/spark_settings.h"

#include <QtCore/QJsonArray>
#include <QtCore/QPointer>

#include <algorithm>
#include <memory>
#include <utility>
#include <vector>

#if defined(SPARK_DESKTOP_BUILD)
#include "boxes/abstract_box.h"
#include "core/application.h"
#include "core/file_utilities.h"
#include "main/main_session.h"
#include "settings.h"
#include "settings/settings_common.h"
#include "ui/boxes/confirm_box.h"
#include "ui/boxes/single_choice_box.h"
#include "ui/layers/generic_box.h"
#include "ui/toast/toast.h"
#include "ui/vertical_list.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/checkbox.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/widgets/labels.h"
#include "ui/wrap/vertical_layout.h"
#include "window/window_controller.h"
#include "window/window_session_controller.h"
#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_settings.h"
#include "styles/style_widgets.h"

#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QSet>
#else // SPARK_DESKTOP_BUILD
#include <QtWidgets/QCheckBox>
#include <QtWidgets/QComboBox>
#include <QtWidgets/QFrame>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QListWidget>
#include <QtWidgets/QMessageBox>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QVBoxLayout>
#endif // SPARK_DESKTOP_BUILD

namespace Spark::Ui {

#if defined(SPARK_DESKTOP_BUILD)
namespace {

[[nodiscard]] AccountId ResolvePluginAccountId(
		QWidget *parent,
		AccountId explicitAccountId) {
	if (explicitAccountId != 0) {
		return explicitAccountId;
	}
	if (parent && Core::IsAppLaunched()) {
		if (const auto window = Core::App().findWindow(parent)) {
			if (const auto sessionController = window->sessionController()) {
				return static_cast<AccountId>(
					sessionController->session().userId().bare);
			}
		}
	}
	return host().activeAccountId();
}

void ShowBoxLayer(QWidget *parent, object_ptr<::Ui::BoxContent> box) {
	if (parent && Core::IsAppLaunched()) {
		if (const auto window = Core::App().findWindow(parent)) {
			window->show(std::move(box), ::Ui::LayerOption::KeepOther);
			return;
		}
	}
	::Ui::show(std::move(box), ::Ui::LayerOption::KeepOther);
}

[[nodiscard]] QString ProfileLabel(CompatProfile profile) {
	switch (profile) {
	case CompatProfile::DesktopCompatible:
		return Spark::Tr("Desktop compatible", "Совместим с ПК", "Desktop-kompatibel");
	case CompatProfile::PartialShim:
		return Spark::Tr("Desktop shim", "Адаптация для ПК", "Desktop-Shim");
	case CompatProfile::AndroidUiOnly:
		return Spark::Tr("Android UI skipped", "Android UI пропущен", "Android-UI übersprungen");
	case CompatProfile::Rejected:
		return Spark::Tr("Unsupported", "Не поддерживается", "Nicht unterstützt");
	}
	return Spark::Tr("Unknown", "Неизвестно", "Unbekannt");
}

[[nodiscard]] bool IsPluginLoaded(const QString &pluginId) {
	const auto loaded = Plugins::PythonEngine::instance().loadedPlugins();
	return std::any_of(loaded.begin(), loaded.end(), [&](const PluginMeta &m) {
		return m.id == pluginId;
	});
}

class PluginManagerBox final : public ::Ui::BoxContent {
public:
	PluginManagerBox(QWidget *, AccountId accountId)
	: _accountId(accountId) {
	}

protected:
	void prepare() override;

private:
	void startRuntimeAndRefresh();
	void refreshList();
	void renderDiscovered(const QVector<PluginMeta> &discovered);
	void promptInstallFile();
	void installFromPath(const QString &sourcePath);

	AccountId _accountId = 0;
	::Ui::VerticalLayout *_listLayout = nullptr;
	rpl::variable<QString> _statusText = Spark::Tr(
		"Starting portable Python runtime…",
		"Запуск портативной среды Python…",
		"Portables Python wird gestartet…");
	bool _runtimeReady = false;

};

void PluginManagerBox::prepare() {
	setTitle(Spark::TrValue(
		"Spark Python Plugins",
		"Плагины Python (Spark)",
		"Spark-Python-Plugins"));
	setDimensions(st::boxWideWidth, st::boxMaxListHeight);

	addButton(
		Spark::TrValue("Close", "Закрыть", "Schließen"),
		[=] { closeBox(); });
	addLeftButton(
		Spark::TrValue(
			"Install .plugin…",
			"Установить .plugin…",
			".plugin installieren…"),
		[=] { promptInstallFile(); });

	auto content = object_ptr<::Ui::VerticalLayout>(this);
	const auto layout = content.data();

	::Ui::AddSkip(layout);
	::Ui::AddSubsectionTitle(
		layout,
		Spark::TrValue(
			"Plugin Management",
			"Управление плагинами",
			"Plugin-Verwaltung"));

	::Settings::AddButtonWithIcon(
		layout,
		Spark::TrValue(
			"Install .plugin File…",
			"Установить файл .plugin…",
			".plugin-Datei installieren…"),
		st::settingsButtonLight,
		{ &st::menuIconAdd }
	)->setClickedCallback([=] {
		promptInstallFile();
	});

	::Settings::AddButtonWithIcon(
		layout,
		Spark::TrValue(
			"Open Plugins Folder",
			"Открыть папку плагинов",
			"Plugin-Ordner öffnen"),
		st::settingsButton,
		{ &st::menuIconShowInFolder }
	)->setClickedCallback([] {
		::File::Launch(SparkSettings::pluginsDir());
	});

	::Settings::AddButtonWithIcon(
		layout,
		Spark::TrValue(
			"Reload Plugins",
			"Перезагрузить плагины",
			"Plugins neu laden"),
		st::settingsButton,
		{ &st::menuIconRestore }
	)->setClickedCallback([=] {
		startRuntimeAndRefresh();
	});

	::Ui::AddSkip(layout);
	::Ui::AddDividerText(
		layout,
		Spark::TrValue(
			"Plugins execute Python code locally with your user permissions "
			"(not a security sandbox). Install and enable only plugins you "
			"have reviewed and trust.",
			"Плагины выполняют код Python локально с правами вашего пользователя "
			"(без песочницы). Устанавливайте и включайте только проверенные "
			"плагины, которым доверяете.",
			"Plugins führen Python-Code lokal mit Ihren Benutzerrechten aus "
			"(keine Sicherheits-Sandbox). Installieren und aktivieren Sie nur "
			"geprüfte Plugins, denen Sie vertrauen."));

	::Ui::AddSkip(layout);
	::Ui::AddSubsectionTitle(
		layout,
		Spark::TrValue(
			"Discovered Plugins",
			"Найденные плагины",
			"Gefundene Plugins"));

	layout->add(
		object_ptr<::Ui::FlatLabel>(
			layout,
			_statusText.value(),
			st::settingsExperimentalAbout),
		st::settingsExperimentalAboutPadding);

	_listLayout = layout->add(object_ptr<::Ui::VerticalLayout>(layout));
	::Ui::AddSkip(layout);

	setInnerWidget(std::move(content));

	startRuntimeAndRefresh();
}

void PluginManagerBox::startRuntimeAndRefresh() {
	if (!SparkSettings::pluginsEnabled()) {
		_runtimeReady = false;
		_statusText = Spark::Tr(
			"Python plugins are disabled in Spark Settings.",
			"Плагины Python отключены в настройках Spark.",
			"Python-Plugins sind in den Spark-Einstellungen deaktiviert.");
		if (_listLayout) {
			_listLayout->clear();
			if (_listLayout->width() > 0) {
				_listLayout->resizeToWidth(_listLayout->width());
			}
		}
		return;
	}
	_statusText = Spark::Tr(
		"Starting portable Python runtime…",
		"Запуск портативной среды Python…",
		"Portables Python wird gestartet…");
	const auto weak = base::make_weak(this);
	Plugins::PythonEngine::instance().requestStart([weak](bool ok) {
		if (!weak) {
			return;
		}
		weak->_runtimeReady = ok;
		if (ok) {
			weak->refreshList();
		} else {
			weak->_statusText = Spark::Tr(
				"Portable Python/SDK runtime is unavailable.",
				"Портативная среда Python/SDK недоступна.",
				"Portables Python/SDK ist nicht verfügbar.");
		}
	});
}

void PluginManagerBox::refreshList() {
	if (!_runtimeReady) {
		startRuntimeAndRefresh();
		return;
	}
	_statusText = Spark::Tr(
		"Scanning plugins directory…",
		"Сканирование папки плагинов…",
		"Plugin-Ordner wird durchsucht…");
	const auto weak = base::make_weak(this);
	Plugins::PythonEngine::instance().requestDiscover(
		[weak](QVector<PluginMeta> discovered) {
			if (weak) {
				weak->renderDiscovered(discovered);
			}
		});
}

void PluginManagerBox::renderDiscovered(const QVector<PluginMeta> &discovered) {
	if (!_listLayout) {
		return;
	}
	_listLayout->clear();

	if (discovered.isEmpty()) {
		_statusText = Spark::Tr(
			"0 plugins found in plugins directory.",
			"В папке плагинов найдено 0 плагинов.",
			"0 Plugins im Plugin-Ordner gefunden.");
		_listLayout->add(
			object_ptr<::Ui::FlatLabel>(
				_listLayout,
				Spark::Tr(
					"No Python plugins installed yet. Use \"Install .plugin File\" "
					"above to import a trusted .py or .plugin file.",
					"Плагины Python ещё не установлены. Нажмите «Установить файл .plugin» "
					"выше, чтобы импортировать проверенный файл .py или .plugin.",
					"Noch keine Python-Plugins installiert. Verwenden Sie oben "
					"„.plugin-Datei installieren“, um eine vertrauenswürdige .py- oder "
					".plugin-Datei zu importieren."),
				st::settingsSearchNoResults),
			st::settingsSearchNoResultsPadding);
		if (_listLayout->width() > 0) {
			_listLayout->resizeToWidth(_listLayout->width());
		}
		return;
	}

	_statusText = (_accountId != 0)
		? Spark::Tr(
			"%1 plugin(s) discovered. Click a plugin to configure it.",
			"Найдено плагинов: %1. Нажмите на плагин для настройки.",
			"%1 Plugin(s) gefunden. Zum Konfigurieren auf ein Plugin klicken.")
			.arg(discovered.size())
		: Spark::Tr(
			"%1 plugin(s) discovered. Sign in to activate per-account plugins.",
			"Найдено плагинов: %1. Войдите в аккаунт для включения плагинов.",
			"%1 Plugin(s) gefunden. Melde dich an, um Plugins pro Konto zu aktivieren.")
			.arg(discovered.size());

	QSet<QString> loadedIds;
	for (const auto &loaded : Plugins::PythonEngine::instance().loadedPlugins()) {
		loadedIds.insert(loaded.id);
	}

	for (const auto &meta : discovered) {
		const auto isLoaded = loadedIds.contains(meta.id);
		const auto badge = !meta.enabled()
			? Spark::Tr("Rejected", "Отклонён", "Abgelehnt")
			: isLoaded
			? Spark::Tr("Active", "Активен", "Aktiv")
			: ProfileLabel(meta.profile);

		const auto row = ::Settings::AddButtonWithLabel(
			_listLayout,
			rpl::single(meta.name),
			(_accountId != 0 && meta.enabled())
				? rpl::single(QString())
				: rpl::single(badge),
			st::settingsButton,
			{ &st::menuIconExperimental });

		row->setClickedCallback([=, this] {
			PluginSettingsBox::Show(this, meta, _accountId);
		});

		if (_accountId != 0 && meta.enabled()) {
			const auto [toggle, checkView] = ::Settings::AddSeparatedToggle(
				row,
				st::settingsButton,
				isLoaded);

			toggle->clicks() | rpl::on_next([=, this] {
				const auto currentlyChecked = checkView->checked();
				if (!currentlyChecked) {
					const auto confirmText = Spark::Tr(
						"Enable \"%1\" (v%2)?\n\n"
						"This executes Python code with your user, file, and "
						"network permissions (not sandboxed). Enable only "
						"code you reviewed and trust.",
						"Включить «%1» (v%2)?\n\n"
						"Плагин выполняет код Python с вашими правами на файлы и "
						"сеть (без песочницы). Включайте только проверенный код, "
						"которому доверяете.",
						"„%1“ (v%2) aktivieren?\n\n"
						"Dadurch wird Python-Code mit Ihren Benutzer-, Datei- und "
						"Netzwerkrechten ausgeführt (ohne Sandbox). Aktivieren Sie "
						"nur geprüften Code, dem Sie vertrauen.")
						.arg(meta.name, meta.version);
					getDelegate()->show(::Ui::MakeConfirmBox({
						.text = confirmText,
						.confirmed = crl::guard(this, [=](Fn<void()> close) {
							close();
							_statusText = Spark::Tr(
								"Activating %1…",
								"Активация %1…",
								"%1 wird aktiviert…").arg(meta.name);
							const auto activateOnWorker = crl::guard(this, [=] {
								const auto weak = base::make_weak(this);
								const auto viewPtr = checkView;
								Plugins::PythonEngine::instance().requestLoad(
									meta,
									_accountId,
									[weak, viewPtr, name = meta.name](bool ok) {
										if (!weak) {
											return;
										}
										viewPtr->setChecked(
											ok,
											anim::type::normal);
										weak->_statusText = ok
											? Spark::Tr(
												"Enabled %1.",
												"Плагин %1 включён.",
												"%1 aktiviert.").arg(name)
											: Spark::Tr(
												"Failed to enable %1.",
												"Не удалось включить %1.",
												"Aktivierung von %1 fehlgeschlagen.").arg(name);
										weak->showToast(weak->_statusText.current());
									});
							});
							if (!meta.requirements.isEmpty()) {
								_statusText = Spark::Tr(
									"Installing requirements for %1…",
									"Установка зависимостей для %1…",
									"Abhängigkeiten für %1 werden installiert…")
									.arg(meta.name);
								const auto weak = base::make_weak(this);
								const auto metaCopy = meta;
								crl::async([weak, metaCopy, activateOnWorker] {
									const auto reqOk = Plugins::PythonEngine::instance()
										.installRequirements(metaCopy);
									crl::on_main(weak, [weak, reqOk, name = metaCopy.name, activateOnWorker] {
										if (!reqOk) {
											weak->_statusText = Spark::Tr(
												"Failed to install pip requirements for %1.",
												"Не удалось установить pip-зависимости для %1.",
												"Installation der pip-Abhängigkeiten für %1 fehlgeschlagen.")
												.arg(name);
											weak->showToast(weak->_statusText.current());
											return;
										}
										activateOnWorker();
									});
								});
							} else {
								activateOnWorker();
							}
						}),
						.confirmText = Spark::Tr(
							"Trust & Enable",
							"Доверять и включить",
							"Vertrauen & aktivieren"),
						.title = Spark::Tr(
							"Trust Python Plugin",
							"Доверие плагину Python",
							"Python-Plugin vertrauen"),
					}));
				} else {
					const auto weak = base::make_weak(this);
					const auto viewPtr = checkView;
					Plugins::PythonEngine::instance().requestUnload(
						meta.id,
						_accountId,
						[weak, viewPtr, name = meta.name](bool ok) {
							if (!weak) {
								return;
							}
							if (ok) {
								viewPtr->setChecked(false, anim::type::normal);
								weak->_statusText = Spark::Tr(
									"Disabled %1.",
									"Плагин %1 отключён.",
									"%1 deaktiviert.").arg(name);
							} else {
								weak->_statusText = Spark::Tr(
									"Could not disable %1 for this account.",
									"Не удалось отключить %1 для этого аккаунта.",
									"%1 konnte für dieses Konto nicht deaktiviert werden.")
									.arg(name);
							}
							weak->showToast(weak->_statusText.current());
						});
				}
			}, toggle->lifetime());
		}

		auto details = u"v%1"_q.arg(meta.version);
		if (!meta.author.isEmpty()) {
			details += Spark::Tr(
				" · by %1",
				" · автор: %1",
				" · von %1").arg(meta.author);
		}
		details += u" · %1"_q.arg(ProfileLabel(meta.profile));
		if (!meta.description.isEmpty()) {
			details += u"\n%1"_q.arg(meta.description);
		}
		if (!meta.enabled() && !meta.rejectionReason.isEmpty()) {
			details += Spark::Tr(
				"\nReason: %1",
				"\nПричина: %1",
				"\nGrund: %1").arg(meta.rejectionReason);
		}
		_listLayout->add(
			object_ptr<::Ui::FlatLabel>(
				_listLayout,
				details,
				st::settingsExperimentalAbout),
			st::settingsExperimentalAboutPadding);
	}

	if (_listLayout->width() > 0) {
		_listLayout->resizeToWidth(_listLayout->width());
	}
}

void PluginManagerBox::promptInstallFile() {
	const auto pluginsRoot = SparkSettings::pluginsDir();
	if (cDialogLastPath().isEmpty() && QDir(pluginsRoot).exists()) {
		cSetDialogLastPath(pluginsRoot);
	}
	::FileDialog::GetOpenPath(
		this,
		Spark::Tr(
			"Select Spark Python Plugin",
			"Выберите плагин Python для Spark",
			"Spark-Python-Plugin auswählen"),
		Spark::Tr(
			"Python Plugins (*.py *.plugin);;All Files (*.*)",
			"Плагины Python (*.py *.plugin);;Все файлы (*.*)",
			"Python-Plugins (*.py *.plugin);;Alle Dateien (*.*)"),
		crl::guard(this, [=](::FileDialog::OpenResult &&result) {
			if (result.paths.isEmpty() || result.paths.front().isEmpty()) {
				return;
			}
			installFromPath(result.paths.front());
		}));
}

void PluginManagerBox::installFromPath(const QString &sourcePath) {
	const auto srcInfo = QFileInfo(sourcePath);
	if (!srcInfo.exists() || !srcInfo.isFile()) {
		showToast(Spark::Tr(
			"Selected plugin file does not exist.",
			"Выбранный файл плагина не существует.",
			"Die ausgewählte Plugin-Datei existiert nicht."));
		return;
	}
	const auto fileName = srcInfo.fileName();
	const auto destDir = SparkSettings::pluginsDir();
	const auto destPath = QDir(destDir).filePath(fileName);
	const auto sameFile = (QFileInfo(destPath).exists()
		&& srcInfo.canonicalFilePath() == QFileInfo(destPath).canonicalFilePath());

	if (sameFile) {
		showToast(Spark::Tr(
			"%1 is already in the plugins folder.",
			"Файл %1 уже находится в папке плагинов.",
			"%1 befindet sich bereits im Plugin-Ordner.").arg(fileName));
		startRuntimeAndRefresh();
		return;
	}

	const auto existsAlready = QFileInfo::exists(destPath);
	const auto confirmMsg = existsAlready
		? Spark::Tr(
			"Replace existing \"%1\" in your Spark plugins folder?\n\n"
			"Install only Python code you reviewed and trust.",
			"Заменить существующий файл «%1» в папке плагинов Spark?\n\n"
			"Устанавливайте только проверенный код Python, которому доверяете.",
			"Vorhandene Datei „%1“ im Spark-Plugin-Ordner ersetzen?\n\n"
			"Installieren Sie nur geprüften Python-Code, dem Sie vertrauen.")
			.arg(fileName)
		: Spark::Tr(
			"Copy \"%1\" into your Spark plugins folder?\n\n"
			"Plugins are not enabled until you explicitly trust and "
			"activate them.",
			"Скопировать «%1» в папку плагинов Spark?\n\n"
			"Плагины не запускаются, пока вы явно не разрешите их "
			"включение.",
			"„%1“ in den Spark-Plugin-Ordner kopieren?\n\n"
			"Plugins werden erst ausgeführt, wenn Sie ihnen ausdrücklich "
			"vertrauen und sie aktivieren.")
			.arg(fileName);

	getDelegate()->show(::Ui::MakeConfirmBox({
		.text = confirmMsg,
		.confirmed = crl::guard(this, [=](Fn<void()> close) {
			close();
			const auto weak = base::make_weak(this);
			crl::async([weak, destDir, destPath, sourcePath, fileName] {
				QDir().mkpath(destDir);
				if (QFile::exists(destPath)) {
					QFile::remove(destPath);
				}
				const auto copied = QFile::copy(sourcePath, destPath);
				crl::on_main(weak, [weak, copied, fileName] {
					if (copied) {
						weak->showToast(Spark::Tr(
							"Installed %1.",
							"Установлен плагин %1.",
							"%1 installiert.").arg(fileName));
						weak->startRuntimeAndRefresh();
					} else {
						weak->showToast(Spark::Tr(
							"Failed to copy %1 into plugins folder.",
							"Не удалось скопировать %1 в папку плагинов.",
							"%1 konnte nicht in den Plugin-Ordner kopiert werden.")
							.arg(fileName));
					}
				});
			});
		}),
		.confirmText = existsAlready
			? Spark::Tr("Replace", "Заменить", "Ersetzen")
			: Spark::Tr("Install", "Установить", "Installieren"),
		.title = Spark::Tr(
			"Install Python Plugin",
			"Установка плагина Python",
			"Python-Plugin installieren"),
	}));
}

} // namespace

PluginSettingsBox::PluginSettingsBox(
	QWidget *,
	PluginMeta meta,
	AccountId accountId)
: _meta(std::move(meta))
, _accountId(accountId)
, _statusText(Spark::Tr(
	"Loading plugin configuration…",
	"Загрузка конфигурации плагина…",
	"Plugin-Konfiguration wird geladen…"))
, _pluginLoaded(IsPluginLoaded(_meta.id)) {
}

PluginSettingsBox::~PluginSettingsBox() = default;

void PluginSettingsBox::Show(QWidget *parent, AccountId accountId) {
	ShowPluginManager(parent, accountId);
}

void PluginSettingsBox::Show(
		QWidget *parent,
		const PluginMeta &meta,
		AccountId accountId) {
	if (SparkSettings::streamerMode()) {
		return;
	}
	const auto resolved = ResolvePluginAccountId(parent, accountId);
	ShowBoxLayer(parent, Box<PluginSettingsBox>(meta, resolved));
}

void PluginSettingsBox::prepare() {
	setTitle(rpl::single(_meta.name.isEmpty() ? _meta.id : _meta.name));
	setDimensions(st::boxWideWidth, st::boxMaxListHeight);

	addButton(
		Spark::TrValue("Close", "Закрыть", "Schließen"),
		[=] { closeBox(); });

	auto content = object_ptr<::Ui::VerticalLayout>(this);
	const auto layout = content.data();

	::Ui::AddSkip(layout);
	::Ui::AddSubsectionTitle(
		layout,
		Spark::TrValue(
			"Plugin Overview",
			"Обзор плагина",
			"Plugin-Übersicht"));

	auto summary = u"ID: %1 · v%2 · %3"_q.arg(
		_meta.id,
		_meta.version,
		ProfileLabel(_meta.profile));
	if (!_meta.author.isEmpty()) {
		summary += Spark::Tr(
			"\nAuthor: %1",
			"\nАвтор: %1",
			"\nAutor: %1").arg(_meta.author);
	}
	if (!_meta.description.isEmpty()) {
		summary += u"\n\n%1"_q.arg(_meta.description);
	}
	if (!_meta.enabled() && !_meta.rejectionReason.isEmpty()) {
		summary += Spark::Tr(
			"\n\nUnsupported: %1",
			"\n\nНе поддерживается: %1",
			"\n\nNicht unterstützt: %1").arg(_meta.rejectionReason);
	}
	if (!_meta.warnings.isEmpty()) {
		summary += Spark::Tr(
			"\n\nCompatibility notes:\n• %1",
			"\n\nПримечания о совместимости:\n• %1",
			"\n\nKompatibilitätshinweise:\n• %1").arg(
			_meta.warnings.join(u"\n• "_q));
	}

	const auto summaryLabel = layout->add(
		object_ptr<::Ui::FlatLabel>(layout, summary, st::boxLabel),
		st::boxRowPadding);
	summaryLabel->setSelectable(true);

	if (_accountId != 0 && _meta.enabled()) {
		::Ui::AddSkip(layout);
		const auto enableBtn = ::Settings::AddButtonWithIcon(
			layout,
			Spark::TrValue(
				"Enable Plugin for This Account",
				"Включить плагин для этого аккаунта",
				"Plugin für dieses Konto aktivieren"),
			st::settingsButtonNoIcon);
		enableBtn->toggleOn(_pluginLoaded.value());
		enableBtn->toggledChanges(
		) | rpl::filter([=](bool desired) {
			return desired != _pluginLoaded.current();
		}) | rpl::on_next([=](bool desired) {
			if (desired) {
				_pluginLoaded.force_assign(false);
				getDelegate()->show(::Ui::MakeConfirmBox({
					.text = Spark::Tr(
						"Enable \"%1\"?\n\nPlugins execute Python code "
						"locally with your user permissions (not sandboxed). "
						"Enable only code you trust.",
						"Включить «%1»?\n\nПлагины выполняют код Python "
						"локально с правами вашего пользователя (без песочницы). "
						"Включайте только код, которому доверяете.",
						"„%1“ aktivieren?\n\nPlugins führen Python-Code "
						"lokal mit Ihren Benutzerrechten aus (keine Sandbox). "
						"Aktivieren Sie nur Code, dem Sie vertrauen.")
						.arg(_meta.name),
					.confirmed = crl::guard(this, [=](Fn<void()> close) {
						close();
						_statusText = Spark::Tr(
							"Activating plugin…",
							"Активация плагина…",
							"Plugin wird aktiviert…");
						const auto weak = base::make_weak(this);
						Plugins::PythonEngine::instance().requestLoad(
							_meta,
							_accountId,
							[weak](bool ok) {
								if (!weak) {
									return;
								}
								weak->_pluginLoaded.force_assign(ok);
								weak->_statusText = ok
									? Spark::Tr(
										"Plugin enabled.",
										"Плагин включён.",
										"Plugin aktiviert.")
									: Spark::Tr(
										"Plugin failed to activate.",
										"Не удалось активировать плагин.",
										"Plugin konnte nicht aktiviert werden.");
								weak->showToast(weak->_statusText.current());
								weak->loadDescriptors();
								weak->refreshLogs();
							});
					}),
					.confirmText = Spark::Tr(
						"Trust & Enable",
						"Доверять и включить",
						"Vertrauen & aktivieren"),
					.title = Spark::Tr(
						"Trust Python Plugin",
						"Доверие плагину Python",
						"Python-Plugin vertrauen"),
				}));
			} else {
				const auto weak = base::make_weak(this);
				Plugins::PythonEngine::instance().requestUnload(
					_meta.id,
					_accountId,
					[weak](bool ok) {
						if (!weak) {
							return;
						}
						if (ok) {
							weak->_pluginLoaded.force_assign(false);
							weak->_statusText = Spark::Tr(
								"Plugin disabled.",
								"Плагин отключён.",
								"Plugin deaktiviert.");
							if (weak->_settingsLayout) {
								weak->_settingsLayout->clear();
								if (weak->_settingsLayout->width() > 0) {
									weak->_settingsLayout->resizeToWidth(
										weak->_settingsLayout->width());
								}
							}
						} else {
							weak->_pluginLoaded.force_assign(
								IsPluginLoaded(weak->_meta.id));
							weak->_statusText = Spark::Tr(
								"This account does not own the active plugin instance.",
								"Активный экземпляр плагина принадлежит другому аккаунту.",
								"Dieses Konto besitzt keine aktive Instanz dieses Plugins.");
						}
						weak->showToast(weak->_statusText.current());
						weak->refreshLogs();
					});
			}
		}, enableBtn->lifetime());
	}

	::Ui::AddSkip(layout);
	::Ui::AddDivider(layout);
	::Ui::AddSkip(layout);
	::Ui::AddSubsectionTitle(
		layout,
		Spark::TrValue(
			"Plugin Settings",
			"Настройки плагина",
			"Plugin-Einstellungen"));

	layout->add(
		object_ptr<::Ui::FlatLabel>(
			layout,
			_statusText.value(),
			st::settingsExperimentalAbout),
		st::settingsExperimentalAboutPadding);

	_settingsLayout = layout->add(object_ptr<::Ui::VerticalLayout>(layout));

	::Ui::AddSkip(layout);
	_logsLayout = layout->add(object_ptr<::Ui::VerticalLayout>(layout));
	::Ui::AddSkip(layout);

	setInnerWidget(std::move(content));

	loadDescriptors();
	refreshLogs();
}

void PluginSettingsBox::loadDescriptors() {
	if (!_meta.enabled()) {
		_statusText = _meta.rejectionReason.isEmpty()
			? Spark::Tr(
				"This plugin cannot be loaded on Spark Desktop.",
				"Этот плагин нельзя загрузить в Spark Desktop.",
				"Dieses Plugin kann in Spark Desktop nicht geladen werden.")
			: _meta.rejectionReason;
		return;
	}
	if (_accountId == 0) {
		_statusText = Spark::Tr(
			"Sign in to an account to edit plugin settings.",
			"Войдите в аккаунт, чтобы изменить настройки плагина.",
			"Melde dich bei einem Konto an, um Plugin-Einstellungen zu bearbeiten.");
		return;
	}
	const auto weak = base::make_weak(this);
	Plugins::PythonEngine::instance().requestSettings(
		_meta.id,
		_accountId,
		[weak](QJsonObject response) {
			if (weak) {
				weak->render(response);
			}
		});
}

void PluginSettingsBox::updateSetting(QString key, QJsonValue value) {
	const auto weak = base::make_weak(this);
	Plugins::PythonEngine::instance().requestSettingUpdate(
		_meta.id,
		_accountId,
		std::move(key),
		value,
		[weak](bool accepted) {
			if (!weak) {
				return;
			}
			weak->_statusText = accepted
				? Spark::Tr("Saved.", "Сохранено.", "Gespeichert.")
				: Spark::Tr(
					"Setting rejected; the plugin may be disabled or detached.",
					"Настройка отклонена; возможно, плагин отключён или отвязан.",
					"Einstellung abgelehnt; das Plugin ist möglicherweise deaktiviert oder getrennt.");
			if (!accepted) {
				weak->showToast(weak->_statusText.current());
			}
		});
}

void PluginSettingsBox::render(const QJsonObject &response) {
	if (!_settingsLayout) {
		return;
	}
	_settingsLayout->clear();

	const auto error = response.value(u"error"_q).toString();
	if (!error.isEmpty()) {
		_statusText = error;
		if (_settingsLayout->width() > 0) {
			_settingsLayout->resizeToWidth(_settingsLayout->width());
		}
		return;
	}

	const auto descriptors = response.value(u"settings"_q).toArray();
	_statusText = descriptors.isEmpty()
		? Spark::Tr(
			"This plugin defines no configurable settings.",
			"У этого плагина нет настраиваемых параметров.",
			"Dieses Plugin definiert keine konfigurierbaren Einstellungen.")
		: Spark::Tr(
			"Changes are saved immediately for this account.",
			"Изменения сохраняются сразу для этого аккаунта.",
			"Änderungen werden sofort für dieses Konto gespeichert.");

	for (const auto &entry : descriptors) {
		const auto descriptor = entry.toObject();
		const auto type = descriptor.value(u"type"_q).toString();
		const auto key = descriptor.value(u"key"_q).toString();
		const auto labelText = descriptor.value(u"label"_q).toString(key);
		const auto value = descriptor.value(u"value"_q);

		if (type == u"header"_q) {
			::Ui::AddSkip(_settingsLayout);
			::Ui::AddSubsectionTitle(
				_settingsLayout,
				rpl::single(descriptor.value(u"text"_q).toString(labelText)));
		} else if (type == u"text"_q) {
			_settingsLayout->add(
				object_ptr<::Ui::FlatLabel>(
					_settingsLayout,
					descriptor.value(u"text"_q).toString(),
					st::boxLabel),
				st::boxRowPadding);
		} else if (type == u"divider"_q) {
			::Ui::AddSkip(_settingsLayout);
			::Ui::AddDivider(_settingsLayout);
			::Ui::AddSkip(_settingsLayout);
		} else if (!key.isEmpty() && key != u"enabled"_q) {
			if (type == u"switch"_q) {
				const auto toggle = ::Settings::AddButtonWithIcon(
					_settingsLayout,
					rpl::single(labelText),
					st::settingsButtonNoIcon);
				toggle->toggleOn(rpl::single(value.toBool()));
				toggle->toggledChanges(
				) | rpl::on_next([this, key](bool checked) {
					updateSetting(key, checked);
				}, toggle->lifetime());
			} else if (type == u"input"_q) {
				_settingsLayout->add(
					object_ptr<::Ui::FlatLabel>(
						_settingsLayout,
						labelText,
						st::settingsExperimentalTitle),
					st::settingsExperimentalTitlePadding);

				const auto placeholder = descriptor.value(
					u"placeholder"_q).toString();
				const auto initial = value.toString();
				const auto field = _settingsLayout->add(
					object_ptr<::Ui::InputField>(
						_settingsLayout,
						st::defaultInputField,
						::Ui::InputField::Mode::SingleLine,
						rpl::single(placeholder),
						initial),
					st::boxRowPadding);
				field->setMaxLength(std::clamp(
					descriptor.value(u"max_length"_q).toInt(4096),
					1,
					4096));
				const auto inputType = descriptor.value(
					u"input_type"_q).toString();
				if (inputType == u"password"_q) {
					field->setInputMethodHints(
						Qt::ImhSensitiveData
						| Qt::ImhHiddenText
						| Qt::ImhNoPredictiveText
						| Qt::ImhNoAutoUppercase);
				} else if (inputType == u"email"_q) {
					field->setInputMethodHints(
						Qt::ImhEmailCharactersOnly
						| Qt::ImhNoAutoUppercase
						| Qt::ImhNoPredictiveText);
				} else if (inputType == u"number"_q) {
					field->setInputMethodHints(
						Qt::ImhFormattedNumbersOnly
						| Qt::ImhNoPredictiveText);
				}

				const auto lastSaved = field->lifetime().make_state<QString>(
					initial);
				const auto commit = [this, key, field, lastSaved] {
					const auto current = field->getLastText();
					if (current != *lastSaved) {
						*lastSaved = current;
						updateSetting(key, current);
					}
				};
				field->submits(
				) | rpl::on_next([=](Qt::KeyboardModifiers) {
					commit();
				}, field->lifetime());
				field->focusedChanges(
				) | rpl::filter([](bool focused) {
					return !focused;
				}) | rpl::on_next([=](bool) {
					commit();
				}, field->lifetime());
			} else if (type == u"selector"_q) {
				const auto optionsJson = descriptor.value(
					u"options"_q).toArray();
				if (optionsJson.isEmpty()) {
					continue;
				}
				auto optionLabels = std::vector<QString>();
				auto optionValues = std::vector<QJsonValue>();
				auto initialIndex = 0;
				for (auto i = 0; i < optionsJson.size(); ++i) {
					const auto opt = optionsJson[i].toObject();
					const auto optVal = opt.value(u"value"_q);
					optionLabels.push_back(opt.value(u"label"_q).toString());
					optionValues.push_back(optVal);
					if (optVal == value) {
						initialIndex = i;
					}
				}
				const auto selectedIdx = _settingsLayout->lifetime()
					.make_state<int>(initialIndex);
				const auto currentLabel = _settingsLayout->lifetime()
					.make_state<rpl::variable<QString>>(
						optionLabels[initialIndex]);

				const auto btn = ::Settings::AddButtonWithLabel(
					_settingsLayout,
					rpl::single(labelText),
					currentLabel->value(),
					st::settingsButtonNoIcon);
				btn->setClickedCallback([=, this] {
					getDelegate()->show(Box([=, this](
							not_null<::Ui::GenericBox*> box) {
						::SingleChoiceBox(box, {
							.title = rpl::single(labelText),
							.options = optionLabels,
							.initialSelection = *selectedIdx,
							.callback = crl::guard(this, [=, this](int idx) {
								if (idx >= 0
									&& idx < int(optionValues.size())) {
									*selectedIdx = idx;
									*currentLabel = optionLabels[idx];
									updateSetting(key, optionValues[idx]);
								}
							}),
						});
					}));
				});
			}
		}
	}

	if (_settingsLayout->width() > 0) {
		_settingsLayout->resizeToWidth(_settingsLayout->width());
	}
}

void PluginSettingsBox::refreshLogs() {
	if (!_logsLayout) {
		return;
	}
	_logsLayout->clear();
	const auto logs = Plugins::PythonEngine::instance().consoleLog(_meta.id);
	if (!logs.isEmpty()) {
		::Ui::AddDivider(_logsLayout);
		::Ui::AddSkip(_logsLayout);
		::Ui::AddSubsectionTitle(
			_logsLayout,
			Spark::TrValue(
				"Console Output",
				"Вывод консоли",
				"Konsolenausgabe"));
		const auto logLabel = _logsLayout->add(
			object_ptr<::Ui::FlatLabel>(
				_logsLayout,
				logs,
				st::settingsExperimentalAbout),
			st::boxRowPadding);
		logLabel->setSelectable(true);
	}
	if (_logsLayout->width() > 0) {
		_logsLayout->resizeToWidth(_logsLayout->width());
	}
}

void ShowPluginManager(QWidget *parent, AccountId accountId) {
	if (SparkSettings::streamerMode()) {
		return;
	}
	const auto resolved = ResolvePluginAccountId(parent, accountId);
	ShowBoxLayer(parent, Box<PluginManagerBox>(resolved));
}

#else // SPARK_DESKTOP_BUILD

PluginSettingsBox::PluginSettingsBox(
	QWidget *parent,
	PluginMeta meta,
	AccountId accountId)
: QDialog(parent)
, _meta(std::move(meta))
, _accountId(accountId) {
	setAttribute(Qt::WA_DeleteOnClose);
	setProperty("sparkSensitiveOverlay", true);
	setWindowTitle(
		Spark::Tr(
			"Spark — Plugin Settings: %1",
			"Spark — Настройки плагина: %1",
			"Spark — Plugin-Einstellungen: %1").arg(_meta.name));
	_layout = new QVBoxLayout(this);
	_status = new QLabel(
		Spark::Tr(
			"Loading this account's plugin settings…",
			"Загрузка настроек плагина для этого аккаунта…",
			"Plugin-Einstellungen dieses Kontos werden geladen…"),
		this);
	_status->setWordWrap(true);
	_status->setTextFormat(Qt::PlainText);
	_layout->addWidget(_status);
	const auto guard = QPointer<PluginSettingsBox>(this);
	Plugins::PythonEngine::instance().requestSettings(
		_meta.id,
		_accountId,
		[guard](QJsonObject response) {
			if (guard) {
				guard->render(response);
			}
		});
}

void PluginSettingsBox::Show(QWidget *parent, AccountId accountId) {
	ShowPluginManager(parent, accountId);
}

void PluginSettingsBox::Show(
		QWidget *parent,
		const PluginMeta &meta,
		AccountId accountId) {
	if (!parent || SparkSettings::streamerMode()) {
		return;
	}
	if (!accountId) {
		accountId = host().activeAccountId();
	}
	const auto box = new PluginSettingsBox(parent, meta, accountId);
	box->show();
}

void PluginSettingsBox::updateSetting(QString key, QJsonValue value) {
	const auto guard = QPointer<PluginSettingsBox>(this);
	Plugins::PythonEngine::instance().requestSettingUpdate(
		_meta.id,
		_accountId,
		std::move(key),
		value,
		[guard](bool accepted) {
			if (guard) {
				guard->_status->setText(accepted
					? Spark::Tr("Saved.", "Сохранено.", "Gespeichert.")
					: Spark::Tr(
						"Setting rejected; the plugin may have been disabled or detached.",
						"Настройка отклонена; возможно, плагин был отключён или отвязан.",
						"Einstellung abgelehnt; das Plugin wurde möglicherweise deaktiviert oder getrennt."));
			}
		});
}

void PluginSettingsBox::render(const QJsonObject &response) {
	const auto error = response.value(QStringLiteral("error")).toString();
	if (!error.isEmpty()) {
		_status->setText(error);
		return;
	}
	const auto descriptors = response.value(QStringLiteral("settings")).toArray();
	_status->setText(descriptors.isEmpty()
		? Spark::Tr(
			"This plugin defines no settings.",
			"У этого плагина нет настроек.",
			"Dieses Plugin definiert keine Einstellungen.")
		: Spark::Tr(
			"Changes are saved for this loaded plugin instance.",
			"Изменения сохраняются для этого запущенного экземпляра плагина.",
			"Änderungen werden für diese geladene Plugin-Instanz gespeichert."));
	for (const auto &entry : descriptors) {
		const auto descriptor = entry.toObject();
		const auto type = descriptor.value(QStringLiteral("type")).toString();
		const auto key = descriptor.value(QStringLiteral("key")).toString();
		const auto labelText = descriptor.value(QStringLiteral("label")).toString(key);
		const auto value = descriptor.value(QStringLiteral("value"));
		if (type == QStringLiteral("header") || type == QStringLiteral("text")) {
			const auto label = new QLabel(
				descriptor.value(QStringLiteral("text")).toString(),
				this);
			label->setWordWrap(true);
			label->setTextFormat(Qt::PlainText);
			_layout->addWidget(label);
		} else if (type == QStringLiteral("divider")) {
			const auto line = new QFrame(this);
			line->setFrameShape(QFrame::HLine);
			_layout->addWidget(line);
		} else if (!key.isEmpty() && key != QStringLiteral("enabled")) {
			if (type == QStringLiteral("switch")) {
				const auto field = new QCheckBox(labelText, this);
				field->setChecked(value.toBool());
				_layout->addWidget(field);
				connect(field, &QCheckBox::toggled, this, [this, key](bool checked) {
					updateSetting(key, checked);
				});
			} else if (type == QStringLiteral("input")) {
				const auto label = new QLabel(labelText, this);
				label->setTextFormat(Qt::PlainText);
				_layout->addWidget(label);
				const auto field = new QLineEdit(value.toString(), this);
				field->setPlaceholderText(
					descriptor.value(QStringLiteral("placeholder")).toString());
				field->setMaxLength(std::clamp(
					descriptor.value(QStringLiteral("max_length")).toInt(4096),
					1,
					4096));
				const auto inputType = descriptor.value(
					QStringLiteral("input_type")).toString();
				if (inputType == QStringLiteral("password")) {
					field->setEchoMode(QLineEdit::Password);
					field->setInputMethodHints(Qt::ImhSensitiveData);
				} else if (inputType == QStringLiteral("email")) {
					field->setInputMethodHints(
						Qt::ImhEmailCharactersOnly
						| Qt::ImhNoAutoUppercase
						| Qt::ImhNoPredictiveText);
				} else if (inputType == QStringLiteral("number")) {
					field->setInputMethodHints(
						Qt::ImhFormattedNumbersOnly
						| Qt::ImhNoPredictiveText);
				}
				_layout->addWidget(field);
				connect(field, &QLineEdit::editingFinished, this, [this, key, field] {
					updateSetting(key, field->text());
				});
			} else if (type == QStringLiteral("selector")) {
				const auto label = new QLabel(labelText, this);
				label->setTextFormat(Qt::PlainText);
				_layout->addWidget(label);
				const auto field = new QComboBox(this);
				const auto options = descriptor.value(
					QStringLiteral("options")).toArray();
				for (auto i = 0; i < options.size(); ++i) {
					const auto option = options[i].toObject();
					field->addItem(option.value(QStringLiteral("label")).toString());
					if (option.value(QStringLiteral("value")) == value) {
						field->setCurrentIndex(i);
					}
				}
				_layout->addWidget(field);
				connect(
					field,
					&QComboBox::currentIndexChanged,
					this,
					[this, key, options](int index) {
						if (index >= 0 && index < options.size()) {
							updateSetting(
								key,
								options[index].toObject().value(QStringLiteral("value")));
						}
					});
			}
		}
	}
}

void ShowPluginManager(QWidget *parent, AccountId accountId) {
	if (!parent || SparkSettings::streamerMode()) {
		return;
	}
	const auto box = new QDialog(parent);
	box->setAttribute(Qt::WA_DeleteOnClose);
	box->setProperty("sparkSensitiveOverlay", true);
	box->setWindowTitle(Spark::Tr(
		"Spark — trusted Python plugins",
		"Spark — доверенные плагины Python",
		"Spark — vertrauenswürdige Python-Plugins"));
	const auto layout = new QVBoxLayout(box);
	const auto warning = new QLabel(
		Spark::Tr(
			"Plugins are NOT sandboxed. Enable only code you trust. "
			"Native message/app events and settings are supported; "
			"Android UI/Xposed hooks are not.",
			"Плагины НЕ изолированы в песочнице. Включайте только код, которому "
			"доверяете. Поддерживаются нативные события сообщений/приложения и "
			"настройки; хуки Android UI/Xposed не поддерживаются.",
			"Plugins laufen NICHT in einer Sandbox. Aktivieren Sie nur Code, "
			"dem Sie vertrauen. Native Nachrichten-/App-Ereignisse und "
			"Einstellungen werden unterstützt; Android-UI/Xposed-Hooks nicht."),
		box);
	warning->setWordWrap(true);
	warning->setTextFormat(Qt::PlainText);
	layout->addWidget(warning);
	const auto list = new QListWidget(box);
	layout->addWidget(list);
	const auto status = new QLabel(
		Spark::Tr(
			"Starting portable Python…",
			"Запуск портативного Python…",
			"Portables Python wird gestartet…"),
		box);
	status->setWordWrap(true);
	status->setTextFormat(Qt::PlainText);
	layout->addWidget(status);
	const auto enable = new QPushButton(
		Spark::Tr(
			"Trust and enable selected plugin",
			"Доверять и включить выбранный плагин",
			"Ausgewähltem Plugin vertrauen & aktivieren"),
		box);
	const auto disable = new QPushButton(
		Spark::Tr(
			"Disable selected plugin",
			"Отключить выбранный плагин",
			"Ausgewähltes Plugin deaktivieren"),
		box);
	const auto settings = new QPushButton(
		Spark::Tr(
			"Selected plugin settings",
			"Настройки выбранного плагина",
			"Einstellungen des ausgewählten Plugins"),
		box);
	layout->addWidget(enable);
	layout->addWidget(disable);
	layout->addWidget(settings);
	enable->setEnabled(false);
	disable->setEnabled(false);
	settings->setEnabled(false);
	const auto account = accountId ? accountId : host().activeAccountId();
	const auto guard = QPointer<QDialog>(box);
	const auto metas = std::make_shared<QVector<PluginMeta>>();
	const auto refresh = [guard, list, status, metas] {
		Plugins::PythonEngine::instance().requestDiscover(
			[guard, list, status, metas](QVector<PluginMeta> discovered) {
				if (!guard) {
					return;
				}
				*metas = std::move(discovered);
				list->clear();
				for (const auto &meta : *metas) {
					list->addItem(meta.name + (meta.enabled()
						? QString()
						: Spark::Tr(
							" [unsupported/rejected]",
							" [не поддерживается/отклонён]",
							" [nicht unterstützt/abgelehnt]")));
				}
				status->setText(
					Spark::Tr(
						"%1 discovered plugin(s); no code executes until trusted activation.",
						"Найдено плагинов: %1; код не выполняется до явного включения.",
						"%1 Plugin(s) gefunden; bis zur vertrauenswürdigen Aktivierung wird kein Code ausgeführt.")
						.arg(metas->size()));
			});
	};
	QObject::connect(enable, &QPushButton::clicked, box, [guard, list, status, metas, account] {
		const auto row = list->currentRow();
		if (!guard || !account || row < 0 || row >= metas->size()) {
			return;
		}
		const auto meta = (*metas)[row];
		if (!meta.enabled()) {
			status->setText(meta.rejectionReason);
			return;
		}
		if (QMessageBox::warning(
			guard,
			Spark::Tr(
				"Trust plugin code?",
				"Доверять коду плагина?",
				"Plugin-Code vertrauen?"),
			Spark::Tr(
				"This executes arbitrary Python with your process/files/network permissions. It is not a security sandbox. Enable only code you reviewed and trust.",
				"Плагин выполняет произвольный код Python с правами вашего процесса, файлов и сети. Это не песочница. Включайте только проверенный код, которому доверяете.",
				"Dies führt beliebigen Python-Code mit Ihren Prozess-, Datei- und Netzwerkrechten aus. Es ist keine Sandbox. Aktivieren Sie nur geprüften Code, dem Sie vertrauen."),
			QMessageBox::Yes | QMessageBox::No,
			QMessageBox::No) != QMessageBox::Yes) {
			return;
		}
		status->setText(Spark::Tr(
			"Activating on Python worker…",
			"Активация в обработчике Python…",
			"Aktivierung im Python-Worker…"));
		Plugins::PythonEngine::instance().requestLoad(meta, account, [guard, status](bool ok) {
			if (guard) {
				status->setText(ok
					? Spark::Tr("Plugin enabled.", "Плагин включён.", "Plugin aktiviert.")
					: Spark::Tr(
						"Plugin rejected or failed; not enabled.",
						"Плагин отклонён или вызвал ошибку; не включён.",
						"Plugin abgelehnt oder fehlgeschlagen; nicht aktiviert."));
			}
		});
	});
	QObject::connect(disable, &QPushButton::clicked, box, [guard, list, status, metas, account] {
		const auto row = list->currentRow();
		if (!guard || row < 0 || row >= metas->size()) {
			return;
		}
		Plugins::PythonEngine::instance().requestUnload((*metas)[row].id, account, [guard, status](bool ok) {
			if (guard) {
				status->setText(ok
					? Spark::Tr("Plugin disabled.", "Плагин отключён.", "Plugin deaktiviert.")
					: Spark::Tr(
						"This account does not own an enabled instance of this plugin.",
						"У этого аккаунта нет активного экземпляра данного плагина.",
						"Dieses Konto besitzt keine aktivierte Instanz dieses Plugins."));
			}
		});
	});
	QObject::connect(settings, &QPushButton::clicked, box, [guard, list, metas, account] {
		const auto row = list->currentRow();
		if (guard && row >= 0 && row < metas->size()) {
			PluginSettingsBox::Show(guard, (*metas)[row], account);
		}
	});
	Plugins::PythonEngine::instance().requestStart(
		[guard, enable, disable, settings, status, refresh, account](bool ok) {
			if (!guard) {
				return;
			}
			enable->setEnabled(ok && account);
			disable->setEnabled(ok && account);
			settings->setEnabled(ok && account);
			if (ok) {
				refresh();
			} else {
				status->setText(
					Spark::Tr(
						"Portable Python/SDK is unavailable or plugins are disabled.",
						"Портативная среда Python/SDK недоступна или плагины отключены.",
						"Portables Python/SDK ist nicht verfügbar oder Plugins sind deaktiviert."));
			}
		});
	box->show();
}

#endif // SPARK_DESKTOP_BUILD

} // namespace Spark::Ui
