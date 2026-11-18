#include "spark/ui/plugin_settings_box.h"

#include "spark/plugins/spark_plugin_engine.h"
#include "spark/spark_host.h"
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
		return u"Desktop compatible"_q;
	case CompatProfile::PartialShim:
		return u"Desktop shim"_q;
	case CompatProfile::AndroidUiOnly:
		return u"Android UI skipped"_q;
	case CompatProfile::Rejected:
		return u"Unsupported"_q;
	}
	return u"Unknown"_q;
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
	rpl::variable<QString> _statusText = u"Starting portable Python runtime…"_q;
	bool _runtimeReady = false;

};

void PluginManagerBox::prepare() {
	setTitle(rpl::single(u"Spark Python Plugins"_q));
	setDimensions(st::boxWideWidth, st::boxMaxListHeight);

	addButton(rpl::single(u"Close"_q), [=] { closeBox(); });
	addLeftButton(rpl::single(u"Install .py…"_q), [=] { promptInstallFile(); });

	auto content = object_ptr<::Ui::VerticalLayout>(this);
	const auto layout = content.data();

	::Ui::AddSkip(layout);
	::Ui::AddSubsectionTitle(layout, rpl::single(u"Plugin Management"_q));

	::Settings::AddButtonWithIcon(
		layout,
		rpl::single(u"Install Plugin File (.py / .plugin)…"_q),
		st::settingsButtonLight,
		{ &st::menuIconAdd }
	)->setClickedCallback([=] {
		promptInstallFile();
	});

	::Settings::AddButtonWithIcon(
		layout,
		rpl::single(u"Open Plugins Folder"_q),
		st::settingsButton,
		{ &st::menuIconShowInFolder }
	)->setClickedCallback([] {
		::File::Launch(SparkSettings::pluginsDir());
	});

	::Settings::AddButtonWithIcon(
		layout,
		rpl::single(u"Refresh Plugins"_q),
		st::settingsButton,
		{ &st::menuIconRestore }
	)->setClickedCallback([=] {
		startRuntimeAndRefresh();
	});

	::Ui::AddSkip(layout);
	::Ui::AddDividerText(
		layout,
		rpl::single(
			u"Plugins execute Python code locally with your user permissions "
			u"(not a security sandbox). Install and enable only plugins you "
			u"have reviewed and trust."_q));

	::Ui::AddSkip(layout);
	::Ui::AddSubsectionTitle(layout, rpl::single(u"Discovered Plugins"_q));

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
		_statusText = u"Python plugins are disabled in Spark Settings."_q;
		if (_listLayout) {
			_listLayout->clear();
			if (_listLayout->width() > 0) {
				_listLayout->resizeToWidth(_listLayout->width());
			}
		}
		return;
	}
	_statusText = u"Starting portable Python runtime…"_q;
	const auto weak = base::make_weak(this);
	Plugins::PythonEngine::instance().requestStart([weak](bool ok) {
		if (!weak) {
			return;
		}
		weak->_runtimeReady = ok;
		if (ok) {
			weak->refreshList();
		} else {
			weak->_statusText = u"Portable Python/SDK runtime is unavailable."_q;
		}
	});
}

void PluginManagerBox::refreshList() {
	if (!_runtimeReady) {
		startRuntimeAndRefresh();
		return;
	}
	_statusText = u"Scanning plugins directory…"_q;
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
		_statusText = u"0 plugins found in plugins directory."_q;
		_listLayout->add(
			object_ptr<::Ui::FlatLabel>(
				_listLayout,
				u"No Python plugins installed yet. Use \"Install Plugin File\" "
				u"above to import a trusted .py or .plugin file."_q,
				st::settingsSearchNoResults),
			st::settingsSearchNoResultsPadding);
		if (_listLayout->width() > 0) {
			_listLayout->resizeToWidth(_listLayout->width());
		}
		return;
	}

	_statusText = (_accountId != 0)
		? u"%1 plugin(s) discovered. Click a plugin to configure it."_q.arg(
			discovered.size())
		: u"%1 plugin(s) discovered. Sign in to activate per-account plugins."_q.arg(
			discovered.size());

	QSet<QString> loadedIds;
	for (const auto &loaded : Plugins::PythonEngine::instance().loadedPlugins()) {
		loadedIds.insert(loaded.id);
	}

	for (const auto &meta : discovered) {
		const auto isLoaded = loadedIds.contains(meta.id);
		const auto badge = !meta.enabled()
			? u"Rejected"_q
			: isLoaded
			? u"Active"_q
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
					const auto confirmText = u"Enable \"%1\" (v%2)?\n\n"
						u"This executes Python code with your user, file, and "
						u"network permissions (not sandboxed). Enable only "
						u"code you reviewed and trust."_q.arg(
							meta.name,
							meta.version);
					getDelegate()->show(::Ui::MakeConfirmBox({
						.text = confirmText,
						.confirmed = crl::guard(this, [=](Fn<void()> close) {
							close();
							_statusText = u"Activating %1…"_q.arg(meta.name);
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
											? u"Enabled %1."_q.arg(name)
											: u"Failed to enable %1."_q.arg(name);
										weak->showToast(weak->_statusText.current());
									});
							});
							if (!meta.requirements.isEmpty()) {
								_statusText = u"Installing requirements for %1…"_q.arg(
									meta.name);
								const auto weak = base::make_weak(this);
								const auto metaCopy = meta;
								crl::async([weak, metaCopy, activateOnWorker] {
									const auto reqOk = Plugins::PythonEngine::instance()
										.installRequirements(metaCopy);
									crl::on_main(weak, [weak, reqOk, name = metaCopy.name, activateOnWorker] {
										if (!reqOk) {
											weak->_statusText = u"Failed to install pip requirements for %1."_q.arg(
												name);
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
						.confirmText = u"Trust & Enable"_q,
						.title = u"Trust Python Plugin"_q,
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
								weak->_statusText = u"Disabled %1."_q.arg(name);
							} else {
								weak->_statusText = u"Could not disable %1 for this account."_q.arg(
									name);
							}
							weak->showToast(weak->_statusText.current());
						});
				}
			}, toggle->lifetime());
		}

		auto details = u"v%1"_q.arg(meta.version);
		if (!meta.author.isEmpty()) {
			details += u" · by %1"_q.arg(meta.author);
		}
		details += u" · %1"_q.arg(ProfileLabel(meta.profile));
		if (!meta.description.isEmpty()) {
			details += u"\n%1"_q.arg(meta.description);
		}
		if (!meta.enabled() && !meta.rejectionReason.isEmpty()) {
			details += u"\nReason: %1"_q.arg(meta.rejectionReason);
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
		u"Select Spark Python Plugin"_q,
		u"Python Plugins (*.py *.plugin);;All Files (*.*)"_q,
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
		showToast(u"Selected plugin file does not exist."_q);
		return;
	}
	const auto fileName = srcInfo.fileName();
	const auto destDir = SparkSettings::pluginsDir();
	const auto destPath = QDir(destDir).filePath(fileName);
	const auto sameFile = (QFileInfo(destPath).exists()
		&& srcInfo.canonicalFilePath() == QFileInfo(destPath).canonicalFilePath());

	if (sameFile) {
		showToast(u"%1 is already in the plugins folder."_q.arg(fileName));
		startRuntimeAndRefresh();
		return;
	}

	const auto existsAlready = QFileInfo::exists(destPath);
	const auto confirmMsg = existsAlready
		? u"Replace existing \"%1\" in your Spark plugins folder?\n\n"
			u"Install only Python code you reviewed and trust."_q.arg(fileName)
		: u"Copy \"%1\" into your Spark plugins folder?\n\n"
			u"Plugins are not enabled until you explicitly trust and "
			u"activate them."_q.arg(fileName);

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
						weak->showToast(u"Installed %1."_q.arg(fileName));
						weak->startRuntimeAndRefresh();
					} else {
						weak->showToast(u"Failed to copy %1 into plugins folder."_q.arg(
							fileName));
					}
				});
			});
		}),
		.confirmText = existsAlready ? u"Replace"_q : u"Install"_q,
		.title = u"Install Python Plugin"_q,
	}));
}

} // namespace

PluginSettingsBox::PluginSettingsBox(
	QWidget *,
	PluginMeta meta,
	AccountId accountId)
: _meta(std::move(meta))
, _accountId(accountId)
, _statusText(u"Loading plugin configuration…"_q)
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

	addButton(rpl::single(u"Close"_q), [=] { closeBox(); });

	auto content = object_ptr<::Ui::VerticalLayout>(this);
	const auto layout = content.data();

	::Ui::AddSkip(layout);
	::Ui::AddSubsectionTitle(layout, rpl::single(u"Plugin Overview"_q));

	auto summary = u"ID: %1 · v%2 · %3"_q.arg(
		_meta.id,
		_meta.version,
		ProfileLabel(_meta.profile));
	if (!_meta.author.isEmpty()) {
		summary += u"\nAuthor: %1"_q.arg(_meta.author);
	}
	if (!_meta.description.isEmpty()) {
		summary += u"\n\n%1"_q.arg(_meta.description);
	}
	if (!_meta.enabled() && !_meta.rejectionReason.isEmpty()) {
		summary += u"\n\nUnsupported: %1"_q.arg(_meta.rejectionReason);
	}
	if (!_meta.warnings.isEmpty()) {
		summary += u"\n\nCompatibility notes:\n• %1"_q.arg(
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
			rpl::single(u"Enable Plugin for This Account"_q),
			st::settingsButtonNoIcon);
		enableBtn->toggleOn(_pluginLoaded.value());
		enableBtn->toggledChanges(
		) | rpl::filter([=](bool desired) {
			return desired != _pluginLoaded.current();
		}) | rpl::on_next([=](bool desired) {
			if (desired) {
				_pluginLoaded.force_assign(false);
				getDelegate()->show(::Ui::MakeConfirmBox({
					.text = u"Enable \"%1\"?\n\nPlugins execute Python code "
						u"locally with your user permissions (not sandboxed). "
						u"Enable only code you trust."_q.arg(_meta.name),
					.confirmed = crl::guard(this, [=](Fn<void()> close) {
						close();
						_statusText = u"Activating plugin…"_q;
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
									? u"Plugin enabled."_q
									: u"Plugin failed to activate."_q;
								weak->showToast(weak->_statusText.current());
								weak->loadDescriptors();
								weak->refreshLogs();
							});
					}),
					.confirmText = u"Trust & Enable"_q,
					.title = u"Trust Python Plugin"_q,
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
							weak->_statusText = u"Plugin disabled."_q;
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
							weak->_statusText = u"This account does not own the active plugin instance."_q;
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
	::Ui::AddSubsectionTitle(layout, rpl::single(u"Plugin Settings"_q));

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
			? u"This plugin cannot be loaded on Spark Desktop."_q
			: _meta.rejectionReason;
		return;
	}
	if (_accountId == 0) {
		_statusText = u"Sign in to an account to edit plugin settings."_q;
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
				? u"Saved."_q
				: u"Setting rejected; the plugin may be disabled or detached."_q;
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
		? u"This plugin defines no configurable settings."_q
		: u"Changes are saved immediately for this account."_q;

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
			rpl::single(u"Console Output"_q));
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
		QStringLiteral("Spark — Plugin Settings: %1").arg(_meta.name));
	_layout = new QVBoxLayout(this);
	_status = new QLabel(
		QStringLiteral("Loading this account's plugin settings…"),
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
					? QStringLiteral("Saved.")
					: QStringLiteral("Setting rejected; the plugin may have been disabled or detached."));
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
		? QStringLiteral("This plugin defines no settings.")
		: QStringLiteral("Changes are saved for this loaded plugin instance."));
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
	box->setWindowTitle(QStringLiteral("Spark — trusted Python plugins"));
	const auto layout = new QVBoxLayout(box);
	const auto warning = new QLabel(
		QStringLiteral(
			"Plugins are NOT sandboxed. Enable only code you trust. "
			"Native message/app events and settings are supported; "
			"Android UI/Xposed hooks are not."),
		box);
	warning->setWordWrap(true);
	warning->setTextFormat(Qt::PlainText);
	layout->addWidget(warning);
	const auto list = new QListWidget(box);
	layout->addWidget(list);
	const auto status = new QLabel(
		QStringLiteral("Starting portable Python…"),
		box);
	status->setWordWrap(true);
	status->setTextFormat(Qt::PlainText);
	layout->addWidget(status);
	const auto enable = new QPushButton(
		QStringLiteral("Trust and enable selected plugin"),
		box);
	const auto disable = new QPushButton(
		QStringLiteral("Disable selected plugin"),
		box);
	const auto settings = new QPushButton(
		QStringLiteral("Selected plugin settings"),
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
						: QStringLiteral(" [unsupported/rejected]")));
				}
				status->setText(
					QStringLiteral("%1 discovered plugin(s); no code executes until trusted activation.")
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
			QStringLiteral("Trust plugin code?"),
			QStringLiteral("This executes arbitrary Python with your process/files/network permissions. It is not a security sandbox. Enable only code you reviewed and trust."),
			QMessageBox::Yes | QMessageBox::No,
			QMessageBox::No) != QMessageBox::Yes) {
			return;
		}
		status->setText(QStringLiteral("Activating on Python worker…"));
		Plugins::PythonEngine::instance().requestLoad(meta, account, [guard, status](bool ok) {
			if (guard) {
				status->setText(ok
					? QStringLiteral("Plugin enabled.")
					: QStringLiteral("Plugin rejected or failed; not enabled."));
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
					? QStringLiteral("Plugin disabled.")
					: QStringLiteral("This account does not own an enabled instance of this plugin."));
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
					QStringLiteral("Portable Python/SDK is unavailable or plugins are disabled."));
			}
		});
	box->show();
}

#endif // SPARK_DESKTOP_BUILD

} // namespace Spark::Ui
