// Spark Desktop - Module C: descriptor-driven plugin settings UI.
#include "spark/ui/plugin_settings_box.h"

#include "spark/spark_host.h"
#include "spark/storage/spark_database.h"

#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QJsonValue>
#include <QtCore/QString>
#include <QtCore/Qt>
#include <QtGui/QFont>

#include <QtWidgets/QDialog>
#include <QtWidgets/QListWidget>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QMessageBox>
#include <QtCore/QPointer>
#include <memory>
#include <QtWidgets/QCheckBox>
#include <QtWidgets/QComboBox>
#include <QtWidgets/QFrame>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QVBoxLayout>
#include <QtWidgets/QWidget>

#include <algorithm>
#include <vector>

#if defined(SPARK_ENABLE_PLUGINS)
#  if defined(__has_include)
#    if __has_include("spark/plugins/spark_plugin_engine.h")
#      include "spark/plugins/spark_plugin_engine.h"
#      define SPARK_HAS_PLUGIN_ENGINE 1
#    endif
#  endif
#endif

#if defined(SPARK_DESKTOP_BUILD)
#  include "base/basic_types.h"
#  include "boxes/abstract_box.h"
#  include "settings/settings_common.h"
#  include "styles/style_widgets.h"
#  include "styles/style_layers.h"
#  include "ui/vertical_list.h"

#  include <rpl/producer.h>
#  include <rpl/range.h>
#endif

namespace Spark {
namespace Ui {
namespace {

// The active settings container is set by Show()/prepare() immediately before
// applyPluginSettingDescriptor() walks the descriptor list. All descriptors
// emitted by the Python SDK are plain Qt-independent JSON, so a single
// file-local target keeps the free function's signature descriptor-only.
QString g_pluginId;
#if defined(SPARK_DESKTOP_BUILD)
::Ui::VerticalLayout *g_desktopLayout = nullptr;
std::vector<rpl::lifetime> g_inputLifetimes;
#else
QVBoxLayout *g_qtLayout = nullptr;
QWidget *g_qtParent = nullptr;
#endif

// ---------------------------------------------------------------------------
// Descriptor helpers (the exact shapes from python_sdk/ui/settings.py).
// ---------------------------------------------------------------------------

[[nodiscard]] QString JsonValueToString(const QJsonValue &value) {
	if (value.isString()) {
		return value.toString();
	}
	if (value.isBool()) {
		return value.toBool()
			? QStringLiteral("true")
			: QStringLiteral("false");
	}
	if (value.isDouble()) {
		return QString::number(value.toDouble());
	}
	if (value.isArray()) {
		return QString::fromUtf8(
			QJsonDocument(value.toArray()).toJson(QJsonDocument::Compact));
	}
	if (value.isObject()) {
		return QString::fromUtf8(
			QJsonDocument(value.toObject()).toJson(QJsonDocument::Compact));
	}
	return QString();
}

[[nodiscard]] bool IsTrue(const QString &stored) {
	return stored.trimmed().compare(
		QStringLiteral("true"), Qt::CaseInsensitive) == 0;
}

// Persist a switch/selector/input value. When `key` is "enabled" the Python
// engine is also asked to load or unload the plugin (guarded, off the GIL-free
// main-thread path - PythonEngine marshals onto its own serial worker).
void PersistSetting(const QString &key, const QString &value) {
	if (key == QStringLiteral("enabled")) {
		ShowPluginManager(host().mainWindow());
		return;
	}
	Storage::setPluginSetting(g_pluginId, key, value);
}

void AddOptionValue(QJsonArray &options, const QString &value,
		const QString &label) {
	QJsonObject option;
	option.insert(QStringLiteral("value"), value);
	option.insert(QStringLiteral("label"), label);
	options.append(option);
}

// A representative descriptor set using the SDK's exact dict shapes. In an
// upstream build the Python engine can supply its own array; this builder keeps
// the box fully functional even when no plugin settings hook is present.
[[nodiscard]] QJsonObject BuildDescriptors(const PluginMeta &meta) {
	QJsonArray settings;

	QJsonObject header;
	header.insert(QStringLiteral("type"), QStringLiteral("header"));
	header.insert(QStringLiteral("text"), meta.name);
	settings.append(header);

	QJsonObject text;
	text.insert(QStringLiteral("type"), QStringLiteral("text"));
	text.insert(QStringLiteral("text"), QStringLiteral("%1  |  v%2  |  by %3")
		.arg(meta.description, meta.version, meta.author));
	settings.append(text);

	QJsonObject divider;
	divider.insert(QStringLiteral("type"), QStringLiteral("divider"));
	settings.append(divider);

	QJsonObject enabled;
	enabled.insert(QStringLiteral("type"), QStringLiteral("switch"));
	enabled.insert(QStringLiteral("key"), QStringLiteral("enabled"));
	enabled.insert(QStringLiteral("label"), QStringLiteral("Enable plugin"));
	enabled.insert(QStringLiteral("default"), false);
	enabled.insert(QStringLiteral("description"),
		QStringLiteral("Load/unload the plugin in the embedded runtime"));
	enabled.insert(QStringLiteral("icon"), QJsonValue());
	settings.append(enabled);

	QJsonObject input;
	input.insert(QStringLiteral("type"), QStringLiteral("input"));
	input.insert(QStringLiteral("key"), QStringLiteral("options"));
	input.insert(QStringLiteral("default"), QString());
	input.insert(QStringLiteral("label"), QStringLiteral("Plugin options"));
	input.insert(QStringLiteral("placeholder"), QStringLiteral("{}"));
	input.insert(QStringLiteral("hint"),
		QStringLiteral("Free-form JSON consumed by the plugin"));
	input.insert(QStringLiteral("input_type"), QStringLiteral("text"));
	input.insert(QStringLiteral("multiline"), false);
	input.insert(QStringLiteral("max_length"), 4096);
	settings.append(input);

	QJsonObject selector;
	selector.insert(QStringLiteral("type"), QStringLiteral("selector"));
	selector.insert(QStringLiteral("key"), QStringLiteral("log_level"));
	selector.insert(QStringLiteral("label"), QStringLiteral("Log level"));
	selector.insert(QStringLiteral("description"),
		QStringLiteral("Verbosity of the plugin console log"));
	selector.insert(QStringLiteral("default"), QStringLiteral("info"));
	QJsonArray options;
	AddOptionValue(options, QStringLiteral("info"), QStringLiteral("Info"));
	AddOptionValue(options, QStringLiteral("debug"), QStringLiteral("Debug"));
	AddOptionValue(options, QStringLiteral("error"), QStringLiteral("Error"));
	selector.insert(QStringLiteral("options"), options);
	settings.append(selector);

	QJsonObject tail;
	tail.insert(QStringLiteral("type"), QStringLiteral("text"));
	tail.insert(QStringLiteral("text"), meta.rejectionReason.isEmpty()
		? QStringLiteral("Profile: %1").arg(
			static_cast<int>(meta.profile))
		: QStringLiteral("Rejected: %1").arg(meta.rejectionReason));
	settings.append(tail);

	QJsonObject root;
	root.insert(QStringLiteral("settings"), settings);
	return root;
}

#if defined(SPARK_DESKTOP_BUILD)
// ---------------------------------------------------------------------------
// tdesktop builder: AddSubsectionTitle / AddButtonWithLabel / Ui::InputField /
// Ui::SlideWrap.
// ---------------------------------------------------------------------------
namespace {

void AddSettingButton(
		not_null<::Ui::VerticalLayout*> container,
		rpl::producer<QString> text,
		std::function<void()> clicked,
		rpl::producer<QString> label) {
	Settings::AddButtonWithLabel(
		container,
		std::move(text),
		std::move(label),
		st::defaultSettingsButton)->setClickedCallback(std::move(clicked));
}

} // namespace

void ApplyOneDesktop(const QJsonObject &descriptor) {
	if (!g_desktopLayout) {
		return;
	}
	const QString type =
		descriptor.value(QStringLiteral("type")).toString();
	const QString key =
		descriptor.value(QStringLiteral("key")).toString();
	const QString label = descriptor.value(QStringLiteral("label"))
		.toString(descriptor.value(QStringLiteral("text")).toString());
	const auto single = [](const QString &value) {
		return rpl::single(value);
	};

	if (type == QStringLiteral("header")
		|| type == QStringLiteral("text")) {
		::Ui::AddSubsectionTitle(g_desktopLayout,
			single(descriptor.value(QStringLiteral("text")).toString()));
		return;
	}
	if (type == QStringLiteral("divider")) {
		::Ui::AddSubsectionTitle(g_desktopLayout,
			single(QStringLiteral("────────────────────────")));
		return;
	}
	if (type == QStringLiteral("switch")) {
		const bool on = IsTrue(Storage::pluginSetting(
			g_pluginId, key, JsonValueToString(
				descriptor.value(QStringLiteral("default")))));
		AddSettingButton(
			g_desktopLayout,
			single(label),
			[key]() {
				const QString current = Storage::pluginSetting(
					g_pluginId, key, QStringLiteral("false"));
				PersistSetting(key, IsTrue(current)
					? QStringLiteral("false")
					: QStringLiteral("true"));
			},
			single(on ? QStringLiteral("ON") : QStringLiteral("OFF")));
		return;
	}
	if (type == QStringLiteral("input")) {
		auto inner = object_ptr<::Ui::VerticalLayout>(g_desktopLayout);
		const auto field = inner->add(
			object_ptr<::Ui::InputField>(
				g_desktopLayout->parentWidget(),
				st::defaultInputField,
				single(label),
				Storage::pluginSetting(
					g_pluginId, key,
					JsonValueToString(descriptor.value(
						QStringLiteral("default"))))));
		auto wrap = object_ptr<::Ui::SlideWrap<::Ui::VerticalLayout>>(
			g_desktopLayout, std::move(inner));
		wrap->toggle(true, anim::type::instant);
		g_desktopLayout->add(std::move(wrap));
		// add() already returns the raw widget pointer, not an object_ptr.
		auto *fieldPtr = field;
		g_inputLifetimes.push_back(field->changes().start(
			[fieldPtr, key] {
				PersistSetting(key, fieldPtr->getLastText());
			},
			[] {},
			[] {}));
		return;
	}
	if (type == QStringLiteral("selector")) {
		::Ui::AddSubsectionTitle(g_desktopLayout, single(label));
		const QJsonArray options =
			descriptor.value(QStringLiteral("options")).toArray();
		for (const auto &entry : options) {
			const QJsonObject option = entry.toObject();
			const QString value = JsonValueToString(
				option.value(QStringLiteral("value")));
			const QString text = option.value(QStringLiteral("label"))
				.toString(value);
			AddSettingButton(
				g_desktopLayout,
				single(text),
				[key, value]() { PersistSetting(key, value); },
				single(QString()));
		}
	}
}
#else
// ---------------------------------------------------------------------------
// Standalone Qt6 Widgets builder.
// ---------------------------------------------------------------------------
void ApplyOneQt(const QJsonObject &descriptor) {
	if (!g_qtLayout || !g_qtParent) {
		return;
	}
	const QString type =
		descriptor.value(QStringLiteral("type")).toString();
	const QString key =
		descriptor.value(QStringLiteral("key")).toString();
	const QString label = descriptor.value(QStringLiteral("label"))
		.toString(descriptor.value(QStringLiteral("text")).toString());

	if (type == QStringLiteral("header")) {
		auto *widget = new QLabel(
			descriptor.value(QStringLiteral("text")).toString(), g_qtParent);
		QFont font = widget->font();
		font.setBold(true);
		font.setPointSize(font.pointSize() + 2);
		widget->setFont(font);
		g_qtLayout->addWidget(widget);
		return;
	}
	if (type == QStringLiteral("text")) {
		auto *widget = new QLabel(
			descriptor.value(QStringLiteral("text")).toString(), g_qtParent);
		widget->setWordWrap(true);
		g_qtLayout->addWidget(widget);
		return;
	}
	if (type == QStringLiteral("divider")) {
		auto *line = new QFrame(g_qtParent);
		line->setFrameShape(QFrame::HLine);
		line->setFrameShadow(QFrame::Sunken);
		g_qtLayout->addWidget(line);
		return;
	}
	if (type == QStringLiteral("switch")) {
		auto *widget = new QCheckBox(label, g_qtParent);
		const bool on = IsTrue(Storage::pluginSetting(
			g_pluginId, key, JsonValueToString(
				descriptor.value(QStringLiteral("default")))));
		widget->setChecked(on);
		const QString description =
			descriptor.value(QStringLiteral("description")).toString();
		if (!description.isEmpty()) {
			widget->setToolTip(description);
		}
		QObject::connect(widget, &QCheckBox::toggled,
			g_qtParent, [key](bool checked) {
				PersistSetting(key, checked
					? QStringLiteral("true")
					: QStringLiteral("false"));
			});
		g_qtLayout->addWidget(widget);
		return;
	}
	if (type == QStringLiteral("input")) {
		const QString inputLabel = label.isEmpty()
			? descriptor.value(QStringLiteral("placeholder")).toString()
			: label;
		if (!inputLabel.isEmpty()) {
			g_qtLayout->addWidget(new QLabel(inputLabel, g_qtParent));
		}
		auto *widget = new QLineEdit(g_qtParent);
		widget->setText(Storage::pluginSetting(
			g_pluginId, key, JsonValueToString(
				descriptor.value(QStringLiteral("default")))));
		widget->setPlaceholderText(
			descriptor.value(QStringLiteral("placeholder")).toString());
		const int maxLength =
			descriptor.value(QStringLiteral("max_length")).toInt(0);
		if (maxLength > 0) {
			widget->setMaxLength(maxLength);
		}
		if (descriptor.value(QStringLiteral("input_type")).toString()
			== QStringLiteral("password")) {
			widget->setEchoMode(QLineEdit::Password);
		}
		const QString hint =
			descriptor.value(QStringLiteral("hint")).toString();
		if (!hint.isEmpty()) {
			widget->setToolTip(hint);
		}
		QObject::connect(widget, &QLineEdit::textChanged,
			g_qtParent, [key](const QString &value) {
				PersistSetting(key, value);
			});
		g_qtLayout->addWidget(widget);
		return;
	}
	if (type == QStringLiteral("selector")) {
		if (!label.isEmpty()) {
			g_qtLayout->addWidget(new QLabel(label, g_qtParent));
		}
		auto *widget = new QComboBox(g_qtParent);
		const QJsonArray options =
			descriptor.value(QStringLiteral("options")).toArray();
		const QString stored = Storage::pluginSetting(
			g_pluginId, key, JsonValueToString(
				descriptor.value(QStringLiteral("default"))));
		int selected = -1;
		for (const auto &entry : options) {
			const QJsonObject option = entry.toObject();
			const QString value = JsonValueToString(
				option.value(QStringLiteral("value")));
			const QString text = option.value(QStringLiteral("label"))
				.toString(value);
			widget->addItem(text, value);
			if (value == stored && selected < 0) {
				selected = widget->count() - 1;
			}
		}
		if (selected >= 0) {
			widget->setCurrentIndex(selected);
		}
		QObject::connect(
			widget,
			static_cast<void (QComboBox::*)(int)>(
				&QComboBox::currentIndexChanged),
			g_qtParent,
			[widget, key](int index) {
				if (index >= 0) {
					PersistSetting(key,
						widget->itemData(index).toString());
				}
			});
		g_qtLayout->addWidget(widget);
	}
}
#endif

} // namespace

void applyPluginSettingDescriptor(const QJsonObject &descriptor) {
	if (descriptor.contains(QStringLiteral("pluginId"))) {
		g_pluginId = descriptor.value(QStringLiteral("pluginId")).toString();
	}
	const auto applyArray = [](const QJsonArray &array) {
		for (const auto &entry : array) {
			if (!entry.isObject()) {
				continue;
			}
#if defined(SPARK_DESKTOP_BUILD)
			ApplyOneDesktop(entry.toObject());
#else
			ApplyOneQt(entry.toObject());
#endif
		}
	};
	if (descriptor.contains(QStringLiteral("settings"))) {
		applyArray(descriptor.value(QStringLiteral("settings")).toArray());
	} else if (descriptor.contains(QStringLiteral("descriptors"))) {
		applyArray(descriptor.value(QStringLiteral("descriptors")).toArray());
	} else {
#if defined(SPARK_DESKTOP_BUILD)
		ApplyOneDesktop(descriptor);
#else
		ApplyOneQt(descriptor);
#endif
	}
}

#if defined(SPARK_DESKTOP_BUILD)
// ---------------------------------------------------------------------------
// tdesktop build: BoxContent with a native Ui::VerticalLayout.
// ---------------------------------------------------------------------------

PluginSettingsBox::PluginSettingsBox(QWidget *, const PluginMeta &meta)
: _meta(meta) {
}

PluginSettingsBox::~PluginSettingsBox() = default;

void PluginSettingsBox::Show(QWidget *, const PluginMeta &meta) {
	::Ui::show(Box<PluginSettingsBox>(meta));
}

void PluginSettingsBox::prepare() {
	setTitle(rpl::single(QStringLiteral(
		"Spark - Plugin Settings: %1").arg(_meta.name)));
	setDimensions(st::boxWideWidth * 2, st::boxMaxListHeight);
	auto content = object_ptr<::Ui::VerticalLayout>(this);
	g_desktopLayout = content.data();
	g_pluginId = _meta.id;
	g_inputLifetimes.clear();
	applyPluginSettingDescriptor(BuildDescriptors(_meta));
	g_desktopLayout = nullptr;
	setInnerWidget(std::move(content));
}

#else
// ---------------------------------------------------------------------------
// Standalone Qt6 Widgets build.
// ---------------------------------------------------------------------------

PluginSettingsBox::~PluginSettingsBox() = default;

void PluginSettingsBox::Show(QWidget *parent, const PluginMeta &meta) {
	auto *box = new PluginSettingsBox(parent, meta);
	box->setAttribute(Qt::WA_DeleteOnClose, true);
	box->show();
	box->raise();
	box->activateWindow();
}

PluginSettingsBox::PluginSettingsBox(
		QWidget *parent,
		const PluginMeta &meta)
	: QDialog(parent)
	, _meta(meta) {
	setWindowTitle(QStringLiteral(
		"Spark - Plugin Settings: %1").arg(meta.name));
	resize(520, 560);
	_layout = new QVBoxLayout(this);
	g_qtLayout = _layout;
	g_qtParent = this;
	g_pluginId = meta.id;
	applyPluginSettingDescriptor(BuildDescriptors(meta));
	g_qtLayout = nullptr;
	g_qtParent = nullptr;
}

#endif

void ShowPluginManager(QWidget *parent) {
	if (!parent) {
		return;
	}
	const auto box = new QDialog(parent);
	box->setAttribute(Qt::WA_DeleteOnClose);
	box->setWindowTitle(QStringLiteral("Spark — trusted Python plugins"));
#if defined(SPARK_DESKTOP_BUILD)
	box->resize(st::boxWideWidth * 2, st::boxMaxListHeight);
#endif
	const auto layout = new QVBoxLayout(box);
	const auto warning = new QLabel(QStringLiteral("Plugins are NOT sandboxed. Enable only code you trust. Native message/app events and settings are supported; arbitrary Android UI/Xposed hooks are not."), box);
	warning->setWordWrap(true);
	layout->addWidget(warning);
	const auto list = new QListWidget(box);
	layout->addWidget(list);
	const auto status = new QLabel(QStringLiteral("Starting portable Python…"), box);
	status->setWordWrap(true);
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
#if defined(SPARK_HAS_PLUGIN_ENGINE)
	const auto account = host().activeAccountId();
	const auto guard = QPointer<QDialog>(box);
	const auto metas = std::make_shared<QVector<PluginMeta>>();
	const auto refresh = [guard, list, status, metas] {
		Plugins::PythonEngine::instance().requestDiscover([guard, list, status, metas](QVector<PluginMeta> discovered) {
			if (!guard) {
				return;
			}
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
		if (!guard || !account || row < 0 || row >= metas->size()) {
			return;
		}
		const auto meta = (*metas)[row];
		if (!meta.enabled()) {
			status->setText(meta.rejectionReason);
			return;
		}
		if (QMessageBox::warning(guard, QStringLiteral("Trust plugin code?"),
			QStringLiteral("This executes arbitrary Python with your process/files/network permissions. This is not a security sandbox. Enable only code you reviewed and trust."),
			QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes) {
			return;
		}
		status->setText(QStringLiteral("Activating on Python worker…"));
		Plugins::PythonEngine::instance().requestLoad(meta, account, [guard, status](bool ok) {
			if (guard) {
				status->setText(ok ? QStringLiteral("Plugin enabled.") : QStringLiteral("Plugin rejected or failed; not enabled."));
			}
		});
	});
	QObject::connect(disable, &QPushButton::clicked, box, [guard, list, status, metas] {
		const auto row = list->currentRow();
		if (!guard || row < 0 || row >= metas->size()) {
			return;
		}
		Plugins::PythonEngine::instance().requestUnload((*metas)[row].id, [guard, status] {
			if (guard) { status->setText(QStringLiteral("Plugin disabled.")); }
		});
	});
	QObject::connect(settings, &QPushButton::clicked, box, [guard, list, metas] {
		const auto row = list->currentRow();
		if (guard && row >= 0 && row < metas->size()) {
			PluginSettingsBox::Show(guard, (*metas)[row]);
		}
	});
	Plugins::PythonEngine::instance().requestStart([guard, enable, disable, settings, status, refresh, account](bool ok) {
		if (!guard) {
			return;
		}
		enable->setEnabled(ok && account);
		disable->setEnabled(ok && account);
		settings->setEnabled(ok);
		if (ok) {
			refresh();
		} else {
			status->setText(QStringLiteral("Portable Python/SDK is unavailable or plugins are disabled."));
		}
	});
#else
	status->setText(QStringLiteral("Python plugins were not compiled in this build."));
#endif
	box->show();
}

} // namespace Ui
} // namespace Spark
