#include "spark/ui/spark_settings_box.h"

#include "spark/features/anti_delete_controller.h"
#include "spark/spark_host.h"
#include "spark/spark_runtime.h"
#include "spark/spark_settings.h"
#include "spark/ui/command_palette_box.h"
#include "spark/ui/plugin_settings_box.h"

#include <QtCore/QFileInfo>
#include <QtCore/QPointer>
#include <QtCore/QSignalBlocker>
#include <QtWidgets/QApplication>
#include <QtWidgets/QCheckBox>
#include <QtWidgets/QDialogButtonBox>
#include <QtWidgets/QFileDialog>
#include <QtWidgets/QGroupBox>
#include <QtWidgets/QLabel>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QScrollArea>
#include <QtWidgets/QSpinBox>
#include <QtWidgets/QTabWidget>
#include <QtWidgets/QVBoxLayout>

#include <rpl/rpl.h>

#include <utility>

#if defined(SPARK_DESKTOP_BUILD)
#include "styles/style_layers.h"
#endif

namespace Spark::Ui {
namespace {

QLabel *Label(QWidget *parent, const QString &text) {
	const auto label = new QLabel(text, parent);
	label->setTextFormat(Qt::PlainText);
	label->setWordWrap(true);
	return label;
}

QVBoxLayout *Page(QTabWidget *tabs, const QString &title) {
	const auto page = new QWidget(tabs);
	const auto layout = new QVBoxLayout(page);
	const auto scroll = new QScrollArea(tabs);
	scroll->setWidgetResizable(true);
	scroll->setFrameShape(QFrame::NoFrame);
	scroll->setWidget(page);
	tabs->addTab(scroll, title);
	return layout;
}

}

SparkSettingsBox::SparkSettingsBox(QWidget *parent, AccountId accountId)
	: QDialog(parent), _accountId(accountId) {
	setAttribute(Qt::WA_DeleteOnClose);
	setProperty("sparkSensitiveOverlay", true);
	setObjectName(QStringLiteral("sparkSettings"));
	setWindowTitle(QStringLiteral("Spark Settings"));
#if defined(SPARK_DESKTOP_BUILD)
	resize(st::boxWideWidth * 2, st::boxMaxListHeight);
#endif
	const auto layout = new QVBoxLayout(this);
	layout->addWidget(Label(this, QStringLiteral("Spark • local controls\nThese preferences apply to this installation. Existing per-chat ghost overrides take precedence.")));
	const auto tabs = new QTabWidget(this);
	layout->addWidget(tabs);

	const auto privacy = Page(tabs, QStringLiteral("Privacy"));
	const auto ghost = [this, privacy](GhostSubMode mode, const QString &name, const QString &label, const QString &description) {
		addToggle(privacy, name, label,
			[mode] { return SparkSettings::ghostEnabled(mode); },
			[this, mode](bool enabled) {
				auto mask = SparkSettings::ghostSubModes();
				ghostSet(mask, mode, enabled);
				SparkSettings::setGhostSubModes(mask);
				if (enabled && mode == GhostSubMode::OnlineStatus && hasHost(_accountId)) {
					host(_accountId).sendAccountUpdateStatus(true);
				}
			}, description);
	};
	ghost(GhostSubMode::OnlineStatus, QStringLiteral("sparkGhostOffline"), QStringLiteral("Always appear offline"),
		QStringLiteral("Suppress online reports. Sending or other devices can still affect server-visible activity."));
	ghost(GhostSubMode::ReadReceipts, QStringLiteral("sparkGhostReads"), QStringLiteral("Do not send read receipts"),
		QStringLiteral("Keep local read watermarks; do not send automatic read-history requests. Explicit manual reads are intentional."));
	ghost(GhostSubMode::Stories, QStringLiteral("sparkGhostStories"), QStringLiteral("Do not report story views"),
		QStringLiteral("Suppress both story read notifications and view increments."));
	ghost(GhostSubMode::TypingActions, QStringLiteral("sparkGhostTyping"), QStringLiteral("Hide typing / recording / upload activity"),
		QStringLiteral("Gate outbound activity reports, not local recording or transfer progress."));
	addToggle(privacy, QStringLiteral("sparkReadOnSend"), QStringLiteral("Send real reads when replying"),
		[] { return SparkSettings::sendReadOnOutgoing(); },
		[](bool value) { SparkSettings::setSendReadOnOutgoing(value); },
		QStringLiteral("Opt-in exception to ghost reads. Leave off if you want chats to remain unread on the server."));
	const auto panic = new QPushButton(QStringLiteral("Enable streamer cover • Ctrl+Shift+H to exit"), this);
	panic->setObjectName(QStringLiteral("sparkEnableStreamer"));
	panic->setEnabled(_accountId != 0 && hasHost(_accountId));
	privacy->addWidget(panic);
	connect(panic, &QPushButton::clicked, this, [accountId = _accountId] {
		SparkSettings::setStreamerMode(true);
		AntiDeleteController::instance().purgeAll();
		if (hasHost(accountId)) {
			host(accountId).clearDeletedBadges();
		}
		privacyModeChanged(true);
	});
	privacy->addWidget(Label(this, QStringLiteral("Streamer mode covers registered app windows and closes local AI/settings overlays. It is visual protection, not a guarantee against other devices or external capture tools.")));
	privacy->addStretch();

	const auto ai = Page(tabs, QStringLiteral("Local AI"));
	addToggle(ai, QStringLiteral("sparkSemanticSearch"), QStringLiteral("Semantic search"),
		[] { return SparkSettings::semanticSearchEnabled(); },
		[](bool value) { SparkSettings::setSemanticSearchEnabled(value); });
	addToggle(ai, QStringLiteral("sparkWhisper"), QStringLiteral("Local voice transcription"),
		[] { return SparkSettings::voiceTranscriptionEnabled(); },
		[](bool value) { SparkSettings::setVoiceTranscriptionEnabled(value); });
	ai->addWidget(Label(this, QStringLiteral("Qwen: Ctrl+Shift+T translates a draft to English; Ctrl+Shift+R rewrites it. Whisper: use the menu on a downloaded voice message. Search and unread digest: Ctrl+K. Model work runs locally, off the UI thread.")));
	const auto addModel = [this, ai](const QString &label, std::function<QString()> read, std::function<void(QString)> write,
			const QString &filter) {
		const auto button = new QPushButton(label, this);
		const auto status = Label(this, QFileInfo(read()).isFile() ? QStringLiteral("Model file available") : QStringLiteral("Model file missing"));
		ai->addWidget(button);
		ai->addWidget(status);
		connect(button, &QPushButton::clicked, this, [this, read, write, filter, status] {
			const auto path = QFileDialog::getOpenFileName(this, QStringLiteral("Choose local model"), read(), filter);
			if (path.isEmpty()) { return; }
			write(path);
			status->setText(QStringLiteral("Selected: %1").arg(QFileInfo(path).fileName()));
		});
	};
	addModel(QStringLiteral("Choose Qwen GGUF"), [] { return SparkSettings::llmModelPath(); },
		[](QString value) { SparkSettings::setLlmModelPath(value); }, QStringLiteral("GGUF models (*.gguf)"));
	addModel(QStringLiteral("Choose Whisper model"), [] { return SparkSettings::whisperModelPath(); },
		[](QString value) { SparkSettings::setWhisperModelPath(value); }, QStringLiteral("Whisper models (*.bin)"));
	addModel(QStringLiteral("Choose E5 ONNX model"), [] { return SparkSettings::embeddingModelPath(); },
		[](QString value) { SparkSettings::setEmbeddingModelPath(value); }, QStringLiteral("ONNX models (*.onnx)"));
	ai->addWidget(Label(this, QStringLiteral("The embedding model requires its matching tokenizer.json beside it. File availability does not prove model compatibility.")));
	const auto threads = new QSpinBox(this);
	threads->setObjectName(QStringLiteral("sparkLlmThreads"));
	threads->setRange(1, 64);
	threads->setValue(SparkSettings::llmThreads());
	threads->setPrefix(QStringLiteral("Inference threads: "));
	ai->addWidget(threads);
	connect(threads, &QSpinBox::valueChanged, this, [](int value) { SparkSettings::setLlmThreads(value); });
	ai->addStretch();

	const auto history = Page(tabs, QStringLiteral("History"));
	addToggle(history, QStringLiteral("sparkSaveOwnDeletes"), QStringLiteral("Keep messages I delete locally"),
		[] { return SparkSettings::saveSelfDeleted(); }, [](bool value) { SparkSettings::setSaveSelfDeleted(value); });
	addToggle(history, QStringLiteral("sparkSaveTtl"), QStringLiteral("Retain expired messages that were already cached"),
		[] { return SparkSettings::saveTtlExpiredMessages(); }, [](bool value) { SparkSettings::setSaveTtlExpiredMessages(value); },
		QStringLiteral("Local retention only. It cannot recover media or messages this installation never received."));
	history->addWidget(Label(this, QStringLiteral("Anti-recall and edit history capture received content before deletion/editing. Use View Edit & Delete History in a message menu. The archive uses SQLCipher and a protected random local key; account data is not exported here.")));
	const auto opacity = new QSpinBox(this);
	opacity->setRange(10, 100);
	opacity->setValue(qRound(SparkSettings::deletedBubbleOpacity() * 100));
	opacity->setPrefix(QStringLiteral("Deleted bubble opacity: "));
	opacity->setSuffix(QStringLiteral("%"));
	history->addWidget(opacity);
	connect(opacity, &QSpinBox::valueChanged, this, [](int value) { SparkSettings::setDeletedBubbleOpacity(value / 100.); });
	history->addStretch();

	const auto plugins = Page(tabs, QStringLiteral("Plugins"));
	plugins->addWidget(Label(this, QStringLiteral("Desktop Python compatibility layer: native message/app events, menus and descriptor settings. Plugins currently run with process permissions, NOT a security sandbox. Android JVM/Xposed hooks and server entitlements are not provided.")));
	const auto manager = new QPushButton(QStringLiteral("Open trusted plugin manager"), this);
	manager->setObjectName(QStringLiteral("sparkPluginManager"));
	plugins->addWidget(manager);
	connect(manager, &QPushButton::clicked, this, [this] { ShowPluginManager(this); });
	plugins->addStretch();

	const auto buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
	layout->addWidget(buttons);
	connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::close);
	SparkSettings::changes() | rpl::on_next([this](const QString &) {
		refresh();
	}, _changes);
}

SparkSettingsBox::~SparkSettingsBox() {
	_changes.destroy();
	SparkSettings::sync();
}

void SparkSettingsBox::Show(QWidget *parent, AccountId accountId) {
	if (!parent || SparkSettings::streamerMode()) {
		return;
	}
	for (const auto widget : QApplication::topLevelWidgets()) {
		if (widget && widget->objectName() == u"sparkSettings"_q) {
			widget->show();
			widget->raise();
			widget->activateWindow();
			return;
		}
	}
	if (!accountId) {
		accountId = host().activeAccountId();
	}
	const auto box = new SparkSettingsBox(parent, accountId);
	box->show();
	box->raise();
	box->activateWindow();
}

void SparkSettingsBox::addToggle(QVBoxLayout *layout, const QString &name, const QString &label,
		std::function<bool()> read, std::function<void(bool)> write, const QString &description) {
	const auto field = new QCheckBox(label, this);
	field->setObjectName(name);
	field->setChecked(read());
	layout->addWidget(field);
	if (!description.isEmpty()) { layout->addWidget(Label(this, description)); }
	_toggles.emplace_back(field, std::move(read));
	connect(field, &QCheckBox::toggled, this, [write = std::move(write)](bool value) { write(value); });
}

void SparkSettingsBox::refresh() {
	for (const auto &[field, read] : _toggles) {
		const auto blocked = QSignalBlocker(field);
		field->setChecked(read());
	}
}

}
