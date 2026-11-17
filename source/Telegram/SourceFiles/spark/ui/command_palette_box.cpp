#include "spark/ui/command_palette_box.h"

#include "spark/features/anti_delete_controller.h"
#include "spark/spark_host.h"
#include "spark/spark_runtime.h"
#include "spark/spark_settings.h"
#include "spark/ui/plugin_settings_box.h"
#include "spark/ui/spark_settings_box.h"

#include <QtCore/QTimer>
#include <QtGui/QClipboard>
#include <QtWidgets/QApplication>
#include <QtWidgets/QDialog>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QListWidget>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QTextBrowser>
#include <QtWidgets/QVBoxLayout>

#include <algorithm>
#include <functional>
#include <utility>
#include <vector>

#if defined(SPARK_DESKTOP_BUILD)
#include "boxes/abstract_box.h"
#include "settings/settings_common.h"
#include "ui/widgets/buttons.h"
#include "ui/vertical_list.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/wrap/slide_wrap.h"
#include "ui/wrap/vertical_layout.h"
#include <rpl/variable.h>
#include "styles/style_layers.h"
#include "styles/style_widgets.h"
#endif

namespace Spark::Ui {
namespace {

constexpr auto kSearchLimit = 20;
constexpr auto kDigestLimit = 40;
constexpr auto kDebounceMs = 180;

void TextResult(QWidget *parent, const QString &title, const QString &text) {
	if (!parent) {
		return;
	}
	const auto box = new QDialog(parent);
	box->setAttribute(Qt::WA_DeleteOnClose);
	box->setProperty("sparkSensitiveOverlay", true);
	box->setWindowTitle(title);
#if defined(SPARK_DESKTOP_BUILD)
	box->resize(st::boxWideWidth * 2, st::boxMaxListHeight);
#else
	box->resize(parent->size());
#endif
	const auto layout = new QVBoxLayout(box);
	const auto output = new QTextBrowser(box);
	output->setOpenExternalLinks(false);
	output->setOpenLinks(false);
	output->setPlainText(text);
	layout->addWidget(output);
	const auto copy = new QPushButton(QStringLiteral("Copy result"), box);
	layout->addWidget(copy);
	QObject::connect(copy, &QPushButton::clicked, box, [text] {
		QApplication::clipboard()->setText(text);
	});
	const auto close = new QPushButton(QStringLiteral("Close"), box);
	layout->addWidget(close);
	QObject::connect(close, &QPushButton::clicked, box, &QDialog::close);
	box->show();
	box->raise();
}

void DraftResult(
		QPointer<QWidget> window, AccountId accountId, PeerId peerId,
		TopicRootId topicRootId, QString original, QString result, QString error) {
	if (!window || !hasHost(accountId)
		|| host().activeAccountId() != accountId
		|| QApplication::activeWindow() != window->window()
		|| SparkSettings::streamerMode()) {
		return;
	}
	auto &owner = host(accountId);
	if (!error.isEmpty()) {
		owner.showToast(error);
		return;
	}
	if (owner.activePeerId() == peerId && owner.activeTopicRootId() == topicRootId
		&& owner.composerText() == original) {
		owner.setComposerText(result);
		if (owner.composerText() == result) {
			return;
		}
	}
	TextResult(window, QStringLiteral("Spark local AI — draft preserved"), result);
}

struct GhostEntry {
	GhostSubMode mode;
	const char *label;
};

constexpr GhostEntry kGhosts[] = {
	{ GhostSubMode::ReadReceipts, "Read receipts" },
	{ GhostSubMode::Stories, "Stories" },
	{ GhostSubMode::OnlineStatus, "Online status" },
	{ GhostSubMode::TypingActions, "Typing actions" },
};

QString GhostLabel(const GhostEntry &entry) {
	return QStringLiteral("%1: %2").arg(QString::fromUtf8(entry.label),
		SparkSettings::ghostEnabled(entry.mode) ? QStringLiteral("ON") : QStringLiteral("OFF"));
}

}

StreamerModeController::StreamerModeController(QWidget *mainWindow)
	: QObject(mainWindow), _mainWindow(mainWindow) {
}

StreamerModeController::~StreamerModeController() {
	Ai::Engine::cancel(_composerRequest);
}

bool StreamerModeController::streamerActive() const noexcept {
	return SparkSettings::streamerMode();
}

void StreamerModeController::showPalette() {
	if (!streamerActive()) {
		CommandPaletteBox::Show(_mainWindow);
	}
}

void StreamerModeController::toggleStreamer() {
	const auto active = !SparkSettings::streamerMode();
	Ai::Engine::cancel(_composerRequest);
	SparkSettings::setStreamerMode(active);
	privacyModeChanged(active);
	if (active) {
		AntiDeleteController::instance().purgeAll();
	}
	host().blurSensitiveChats(active);
	host().setSparkMenusVisible(!active);
	host().setStreamerOverlaysVisible(active);
	host().clearDeletedBadges();
}

void StreamerModeController::translateDraft() {
	if (streamerActive() || !_mainWindow) {
		return;
	}
	const auto accountId = host().activeAccountId();
	const auto peerId = host().activePeerId();
	const auto topic = host().activeTopicRootId();
	const auto original = host().composerText();
	if (!accountId || original.trimmed().isEmpty()) {
		return;
	}
	Ai::Engine::cancel(_composerRequest);
	const auto window = _mainWindow;
	_composerRequest = Ai::Engine::instance().requestTranslation(accountId, original,
		QStringLiteral("English"), [window, accountId, peerId, topic, original](QString result, QString error) {
			DraftResult(window, accountId, peerId, topic, original, std::move(result), std::move(error));
		});
	host(accountId).showToast(QStringLiteral("Local translation started; repeat to replace/cancel."));
}

void StreamerModeController::rewriteDraft() {
	if (streamerActive() || !_mainWindow) {
		return;
	}
	const auto accountId = host().activeAccountId();
	const auto peerId = host().activePeerId();
	const auto topic = host().activeTopicRootId();
	const auto original = host().composerText();
	if (!accountId || original.trimmed().isEmpty()) {
		return;
	}
	Ai::Engine::cancel(_composerRequest);
	const auto window = _mainWindow;
	_composerRequest = Ai::Engine::instance().requestRewrite(accountId, original,
		QStringLiteral("clear and professional"), [window, accountId, peerId, topic, original](QString result, QString error) {
			DraftResult(window, accountId, peerId, topic, original, std::move(result), std::move(error));
		});
	host(accountId).showToast(QStringLiteral("Local rewrite started; your draft stays unchanged until completion."));
}

void registerSparkHotkeys(QWidget *mainWindow) {
	if (!mainWindow || mainWindow->property("sparkHotkeysInstalled").toBool()) {
		return;
	}
	mainWindow->setProperty("sparkHotkeysInstalled", true);
	const auto controller = new StreamerModeController(mainWindow);
	const auto bind = [&](const QString &keys, void (StreamerModeController::*action)()) {
		const auto shortcut = new QShortcut(QKeySequence(keys), mainWindow);
		shortcut->setContext(Qt::WindowShortcut);
		QObject::connect(shortcut, &QShortcut::activated, controller,
			[controller, action] { (controller->*action)(); });
	};
	bind(QStringLiteral("Ctrl+K"), &StreamerModeController::showPalette);
	bind(QStringLiteral("Ctrl+Shift+H"), &StreamerModeController::toggleStreamer);
	bind(QStringLiteral("Ctrl+Shift+T"), &StreamerModeController::translateDraft);
	bind(QStringLiteral("Ctrl+Shift+R"), &StreamerModeController::rewriteDraft);
}

#if defined(SPARK_DESKTOP_BUILD)
class CommandPaletteBox::DesktopPrivate {
public:
	struct Row {
		rpl::variable<QString> text;
		std::function<void()> action;
		::Ui::SlideWrap<::Ui::VerticalLayout> *wrap = nullptr;
	};
	std::vector<std::unique_ptr<Row>> rows;
	rpl::variable<QString> hint{ QStringLiteral("Search captured messages of this account, fully on-device.") };
	rpl::lifetime lifetime;

};
#endif

CommandPaletteBox::~CommandPaletteBox() {
	Ai::Engine::cancel(_searchRequest);
	Ai::Engine::cancel(_digestRequest);
}

void CommandPaletteBox::search(QString query) {
	Ai::Engine::cancel(_searchRequest);
	_query = query.trimmed();
	if (_query.isEmpty() || _query.startsWith(QLatin1Char('/'))) {
		applyHits({}, {});
		return;
	}
	const auto guard = QPointer<CommandPaletteBox>(this);
	const auto expected = _query;
	_searchRequest = Ai::Engine::instance().requestSearch(_accountId, expected, kSearchLimit, 0,
		[guard, expected](QVector<SearchHit> hits, QString error) {
			if (guard && guard->_query == expected) {
				guard->applyHits(hits, error);
			}
		});
}

void CommandPaletteBox::digest() {
	Ai::Engine::cancel(_digestRequest);
	if (!_accountId) {
		return;
	}
	auto &owner = host(_accountId);
	const auto unread = owner.unreadSnapshots(owner.activePeerId(), owner.activeTopicRootId(), kDigestLimit);
	const auto guard = QPointer<CommandPaletteBox>(this);
	const auto account = _accountId;
	_digestRequest = Ai::Engine::instance().requestDigest(account, unread, kDigestLimit,
		[guard, account, unread](QString text, QString error) {
			if (!guard || host().activeAccountId() != account) {
				return;
			}
			if (!error.isEmpty()) {
				host(account).showToast(error);
				return;
			}
			TextResult(host(account).mainWindow(), QStringLiteral("Spark local digest"), text);
			QVector<SearchHit> citations;
			for (const auto &message : unread) {
				SearchHit hit;
				hit.accountId = account;
				hit.peerId = message.peerId;
				hit.msgId = message.msgId;
				hit.topicRootId = message.topicRootId;
				hit.textPlain = QStringLiteral("Citation %1: %2").arg(message.msgId).arg(message.textPlain.simplified().left(100));
				citations.push_back(std::move(hit));
			}
			guard->applyHits(citations, {});
		});
}

#if defined(SPARK_DESKTOP_BUILD)
CommandPaletteBox::CommandPaletteBox(QWidget *) : _accountId(host().activeAccountId()) {
}

void CommandPaletteBox::Show(QWidget *) {
	::Ui::show(Box<CommandPaletteBox>());
}

void CommandPaletteBox::prepare() {
	setTitle(rpl::single(QStringLiteral("Spark Command Palette")));
	setDimensions(st::boxWideWidth * 2, st::boxMaxListHeight);
	_d = std::make_unique<DesktopPrivate>();
	auto content = object_ptr<::Ui::VerticalLayout>(this);
	const auto layout = content.data();
	const auto input = layout->add(object_ptr<::Ui::InputField>(this, st::defaultInputField,
		rpl::single(QStringLiteral("Search this account's captured messages")), QString()));
	Settings::AddButtonWithLabel(layout, rpl::single(QStringLiteral("Digest unread messages")),
		rpl::single(QStringLiteral("local")), st::defaultSettingsButton)->setClickedCallback([this] { digest(); });
	Settings::AddButtonWithLabel(layout, rpl::single(u"Spark Settings"_q),
		rpl::single(u"privacy, local AI, history"_q), st::defaultSettingsButton)->setClickedCallback([this] {
			SparkSettingsBox::Show(host(_accountId).mainWindow(), _accountId);
		});
	Settings::AddButtonWithLabel(layout, rpl::single(QStringLiteral("Plugin settings")),
		rpl::single(QStringLiteral("trusted Python only")), st::defaultSettingsButton)->setClickedCallback([this] {
			ShowPluginManager(host(_accountId).mainWindow());
		});
	for (const auto &entry : kGhosts) {
		const auto button = Settings::AddButtonWithLabel(layout, rpl::single(GhostLabel(entry)),
			rpl::single(QStringLiteral("toggle")), st::defaultSettingsButton);
		button->setClickedCallback([this, mode = entry.mode] {
			auto mask = SparkSettings::ghostSubModes();
			ghostSet(mask, mode, !ghostHas(mask, mode));
			SparkSettings::setGhostSubModes(mask);
			_d->hint = QStringLiteral("Ghost preference updated.");
		});
	}
	::Ui::AddSubsectionTitle(layout, _d->hint.value());
	for (auto i = 0; i < kSearchLimit; ++i) {
		auto row = std::make_unique<DesktopPrivate::Row>();
		auto inner = object_ptr<::Ui::VerticalLayout>(layout);
		Settings::AddButtonWithLabel(inner.data(), row->text.value(), rpl::single(QString()),
			st::defaultSettingsButton)->setClickedCallback([this, i] {
				const auto &row = _d->rows[static_cast<std::size_t>(i)];
				if (row->action) {
					row->action();
				}
			});
		auto wrap = object_ptr<::Ui::SlideWrap<::Ui::VerticalLayout>>(layout, std::move(inner));
		row->wrap = wrap.data();
		layout->add(std::move(wrap));
		row->wrap->toggle(false, anim::type::instant);
		_d->rows.push_back(std::move(row));
	}
	_debounce = new QTimer(this);
	_debounce->setSingleShot(true);
	_debounce->setInterval(kDebounceMs);
	QObject::connect(_debounce, &QTimer::timeout, this, [this, input] { search(input->getLastText()); });
	_d->lifetime = input->changes().start([this] {
		Ai::Engine::cancel(_searchRequest);
		_debounce->start();
	}, [] {}, [] {});
	setInnerWidget(std::move(content));
}

void CommandPaletteBox::applyHits(const QVector<SearchHit> &hits, const QString &error) {
	if (!_d) {
		return;
	}
	_d->hint = error.isEmpty() ? QStringLiteral("%1 local result(s).").arg(hits.size()) : error;
	for (auto i = 0; i < static_cast<int>(_d->rows.size()); ++i) {
		auto &row = _d->rows[static_cast<std::size_t>(i)];
		if (i < hits.size() && hits[i].accountId == _accountId) {
			const auto hit = hits[i];
			row->text = QStringLiteral("[%1] %2").arg(hit.source == SearchSource::Semantic
				? QStringLiteral("AI") : QStringLiteral("text"), hit.textPlain.simplified().left(120));
			row->action = [hit] { host(hit.accountId).openMessage(hit.peerId, hit.msgId); };
			row->wrap->toggle(true, anim::type::instant);
		} else {
			row->action = {};
			row->wrap->toggle(false, anim::type::instant);
		}
	}
}
#else
CommandPaletteBox::CommandPaletteBox(QWidget *parent)
	: QDialog(parent), _accountId(host().activeAccountId()) {
	setWindowTitle(QStringLiteral("Spark Command Palette"));
	const auto layout = new QVBoxLayout(this);
	_input = new QLineEdit(this);
	_input->setPlaceholderText(QStringLiteral("Search captured messages of this account"));
	_results = new QListWidget(this);
	_hint = new QLabel(this);
	layout->addWidget(_input);
	layout->addWidget(_results);
	layout->addWidget(_hint);
	const auto summary = new QPushButton(QStringLiteral("Digest unread messages"), this);
	layout->addWidget(summary);
	connect(summary, &QPushButton::clicked, this, [this] { digest(); });
	_debounce = new QTimer(this);
	_debounce->setSingleShot(true);
	_debounce->setInterval(kDebounceMs);
	connect(_input, &QLineEdit::textChanged, this, [this] {
		Ai::Engine::cancel(_searchRequest);
		_debounce->start();
	});
	connect(_debounce, &QTimer::timeout, this, [this] { search(_input->text()); });
	connect(_results, &QListWidget::itemActivated, this, [this](QListWidgetItem *) {
		const auto i = _results->currentRow();
		if (i >= 0 && i < _hits.size()) {
			const auto &hit = _hits[i];
			host(hit.accountId).openMessage(hit.peerId, hit.msgId);
		}
	});
}

void CommandPaletteBox::Show(QWidget *parent) {
	const auto box = new CommandPaletteBox(parent);
	box->setAttribute(Qt::WA_DeleteOnClose);
	box->setProperty("sparkSensitiveOverlay", true);
	box->show();
}

void CommandPaletteBox::applyHits(const QVector<SearchHit> &hits, const QString &error) {
	_hits = hits;
	_results->clear();
	for (const auto &hit : hits) {
		if (hit.accountId == _accountId) {
			_results->addItem(hit.textPlain.simplified().left(160));
		}
	}
	_hint->setText(error.isEmpty() ? QStringLiteral("%1 local results").arg(hits.size()) : error);
}
#endif

void ShowLocalTranscription(QWidget *parent, AccountId accountId, const QString &mediaPath) {
	if (!parent || !accountId || mediaPath.isEmpty() || SparkSettings::streamerMode()) {
		return;
	}
	const auto box = new QDialog(parent);
	box->setAttribute(Qt::WA_DeleteOnClose);
	box->setProperty("sparkSensitiveOverlay", true);
	box->setWindowTitle(QStringLiteral("Spark local Whisper transcription"));
#if defined(SPARK_DESKTOP_BUILD)
	box->resize(st::boxWideWidth * 2, st::boxMaxListHeight);
#endif
	const auto layout = new QVBoxLayout(box);
	const auto output = new QTextBrowser(box);
	output->setPlainText(QStringLiteral("Transcribing locally…"));
	output->setOpenExternalLinks(false);
	layout->addWidget(output);
	const auto cancel = new QPushButton(QStringLiteral("Cancel / Close"), box);
	layout->addWidget(cancel);
	QObject::connect(cancel, &QPushButton::clicked, box, &QDialog::close);
	const auto guard = QPointer<QDialog>(box);
	const auto request = Ai::Engine::instance().requestTranscription(accountId, mediaPath,
		[guard, output, accountId](QString text, QString error) {
			if (guard && host().activeAccountId() == accountId) {
				output->setPlainText(error.isEmpty() ? text : error);
			}
		});
	QObject::connect(box, &QObject::destroyed, [request] { Ai::Engine::cancel(request); });
	box->show();
}

}
