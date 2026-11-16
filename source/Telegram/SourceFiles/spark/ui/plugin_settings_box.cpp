#include "spark/ui/plugin_settings_box.h"

#include "spark/plugins/spark_plugin_engine.h"
#include "spark/spark_host.h"
#include "spark/spark_settings.h"

#include <QtCore/QJsonArray>
#include <QtCore/QPointer>
#include <QtWidgets/QCheckBox>
#include <QtWidgets/QComboBox>
#include <QtWidgets/QFrame>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QListWidget>
#include <QtWidgets/QMessageBox>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QVBoxLayout>

#include <algorithm>
#include <memory>
#include <utility>

#if defined(SPARK_DESKTOP_BUILD)
#include "styles/style_layers.h"
#endif

namespace Spark::Ui {

PluginSettingsBox::PluginSettingsBox(QWidget *parent, PluginMeta meta, AccountId accountId)
	: QDialog(parent), _meta(std::move(meta)), _accountId(accountId) {
	setAttribute(Qt::WA_DeleteOnClose);
	setProperty("sparkSensitiveOverlay", true);
	setWindowTitle(QStringLiteral("Spark — Plugin Settings: %1").arg(_meta.name));
#if defined(SPARK_DESKTOP_BUILD)
	resize(st::boxWideWidth * 2, st::boxMaxListHeight);
#endif
	_layout = new QVBoxLayout(this);
	_status = new QLabel(QStringLiteral("Loading this account's plugin settings…"), this);
	_status->setWordWrap(true);
	_status->setTextFormat(Qt::PlainText);
	_layout->addWidget(_status);
	const auto guard = QPointer<PluginSettingsBox>(this);
	Plugins::PythonEngine::instance().requestSettings(_meta.id, _accountId, [guard](QJsonObject response) {
		if (guard) { guard->render(response); }
	});
}

void PluginSettingsBox::Show(QWidget *parent, const PluginMeta &meta, AccountId accountId) {
	if (!parent || SparkSettings::streamerMode()) { return; }
	if (!accountId) { accountId = host().activeAccountId(); }
	const auto box = new PluginSettingsBox(parent, meta, accountId);
	box->show();
}

void PluginSettingsBox::updateSetting(QString key, QJsonValue value) {
	const auto guard = QPointer<PluginSettingsBox>(this);
	Plugins::PythonEngine::instance().requestSettingUpdate(_meta.id, _accountId, std::move(key), value,
		[guard](bool accepted) {
			if (guard) {
				guard->_status->setText(accepted ? QStringLiteral("Saved.")
					: QStringLiteral("Setting rejected; the plugin may have been disabled or detached."));
			}
		});
}

void PluginSettingsBox::render(const QJsonObject &response) {
	const auto error = response.value(QStringLiteral("error")).toString();
	if (!error.isEmpty()) { _status->setText(error); return; }
	const auto descriptors = response.value(QStringLiteral("settings")).toArray();
	_status->setText(descriptors.isEmpty() ? QStringLiteral("This plugin defines no settings.")
		: QStringLiteral("Changes are saved for this loaded plugin instance."));
	for (const auto &entry : descriptors) {
		const auto descriptor = entry.toObject();
		const auto type = descriptor.value(QStringLiteral("type")).toString();
		const auto key = descriptor.value(QStringLiteral("key")).toString();
		const auto labelText = descriptor.value(QStringLiteral("label")).toString(key);
		const auto value = descriptor.value(QStringLiteral("value"));
		if (type == QStringLiteral("header") || type == QStringLiteral("text")) {
			const auto label = new QLabel(descriptor.value(QStringLiteral("text")).toString(), this);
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
				field->setPlaceholderText(descriptor.value(QStringLiteral("placeholder")).toString());
				field->setMaxLength(std::clamp(descriptor.value(QStringLiteral("max_length")).toInt(4096), 1, 4096));
				const auto inputType = descriptor.value(QStringLiteral("input_type")).toString();
				if (inputType == QStringLiteral("password")) {
					field->setEchoMode(QLineEdit::Password);
					field->setInputMethodHints(Qt::ImhSensitiveData);
				} else if (inputType == QStringLiteral("email")) {
					field->setInputMethodHints(Qt::ImhEmailCharactersOnly | Qt::ImhNoAutoUppercase | Qt::ImhNoPredictiveText);
				} else if (inputType == QStringLiteral("number")) {
					field->setInputMethodHints(Qt::ImhFormattedNumbersOnly | Qt::ImhNoPredictiveText);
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
				const auto options = descriptor.value(QStringLiteral("options")).toArray();
				for (auto i = 0; i < options.size(); ++i) {
					const auto option = options[i].toObject();
					field->addItem(option.value(QStringLiteral("label")).toString());
					if (option.value(QStringLiteral("value")) == value) { field->setCurrentIndex(i); }
				}
				_layout->addWidget(field);
				connect(field, &QComboBox::currentIndexChanged, this, [this, key, options](int index) {
					if (index >= 0 && index < options.size()) {
						updateSetting(key, options[index].toObject().value(QStringLiteral("value")));
					}
				});
			}
		}
	}
}

void ShowPluginManager(QWidget *parent) {
	if (!parent || SparkSettings::streamerMode()) { return; }
	const auto box = new QDialog(parent);
	box->setAttribute(Qt::WA_DeleteOnClose);
	box->setProperty("sparkSensitiveOverlay", true);
	box->setWindowTitle(QStringLiteral("Spark — trusted Python plugins"));
#if defined(SPARK_DESKTOP_BUILD)
	box->resize(st::boxWideWidth * 2, st::boxMaxListHeight);
#endif
	const auto layout = new QVBoxLayout(box);
	const auto warning = new QLabel(QStringLiteral("Plugins are NOT sandboxed. Enable only code you trust. Native message/app events and settings are supported; Android UI/Xposed hooks are not."), box);
	warning->setWordWrap(true);
	warning->setTextFormat(Qt::PlainText);
	layout->addWidget(warning);
	const auto list = new QListWidget(box);
	layout->addWidget(list);
	const auto status = new QLabel(QStringLiteral("Starting portable Python…"), box);
	status->setWordWrap(true);
	status->setTextFormat(Qt::PlainText);
	layout->addWidget(status);
	const auto enable = new QPushButton(QStringLiteral("Trust and enable selected plugin"), box);
	const auto disable = new QPushButton(QStringLiteral("Disable selected plugin"), box);
	const auto settings = new QPushButton(QStringLiteral("Selected plugin settings"), box);
	layout->addWidget(enable);
	layout->addWidget(disable);
	layout->addWidget(settings);
	enable->setEnabled(false);
	disable->setEnabled(false);
	settings->setEnabled(false);
	const auto account = host().activeAccountId();
	const auto guard = QPointer<QDialog>(box);
	const auto metas = std::make_shared<QVector<PluginMeta>>();
	const auto refresh = [guard, list, status, metas] {
		Plugins::PythonEngine::instance().requestDiscover([guard, list, status, metas](QVector<PluginMeta> discovered) {
			if (!guard) { return; }
			*metas = std::move(discovered);
			list->clear();
			for (const auto &meta : *metas) {
				list->addItem(meta.name + (meta.enabled() ? QString() : QStringLiteral(" [unsupported/rejected]")));
			}
			status->setText(QStringLiteral("%1 discovered plugin(s); no code executes until trusted activation.").arg(metas->size()));
		});
	};
	QObject::connect(enable, &QPushButton::clicked, box, [guard, list, status, metas, account] {
		const auto row = list->currentRow();
		if (!guard || !account || row < 0 || row >= metas->size()) { return; }
		const auto meta = (*metas)[row];
		if (!meta.enabled()) { status->setText(meta.rejectionReason); return; }
		if (QMessageBox::warning(guard, QStringLiteral("Trust plugin code?"),
			QStringLiteral("This executes arbitrary Python with your process/files/network permissions. It is not a security sandbox. Enable only code you reviewed and trust."),
			QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes) { return; }
		status->setText(QStringLiteral("Activating on Python worker…"));
		Plugins::PythonEngine::instance().requestLoad(meta, account, [guard, status](bool ok) {
			if (guard) { status->setText(ok ? QStringLiteral("Plugin enabled.") : QStringLiteral("Plugin rejected or failed; not enabled.")); }
		});
	});
	QObject::connect(disable, &QPushButton::clicked, box, [guard, list, status, metas, account] {
		const auto row = list->currentRow();
		if (!guard || row < 0 || row >= metas->size()) { return; }
		Plugins::PythonEngine::instance().requestUnload((*metas)[row].id, account, [guard, status](bool ok) {
			if (guard) { status->setText(ok ? QStringLiteral("Plugin disabled.")
				: QStringLiteral("This account does not own an enabled instance of this plugin.")); }
		});
	});
	QObject::connect(settings, &QPushButton::clicked, box, [guard, list, metas, account] {
		const auto row = list->currentRow();
		if (guard && row >= 0 && row < metas->size()) {
			PluginSettingsBox::Show(guard, (*metas)[row], account);
		}
	});
	Plugins::PythonEngine::instance().requestStart([guard, enable, disable, settings, status, refresh, account](bool ok) {
		if (!guard) { return; }
		enable->setEnabled(ok && account);
		disable->setEnabled(ok && account);
		settings->setEnabled(ok && account);
		if (ok) { refresh(); }
		else { status->setText(QStringLiteral("Portable Python/SDK is unavailable or plugins are disabled.")); }
	});
	box->show();
}

}
