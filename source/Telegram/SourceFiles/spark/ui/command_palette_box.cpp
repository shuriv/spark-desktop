#include "spark/ui/command_palette_box.h"

#include "spark/features/anti_delete_controller.h"
#include "spark/features/spark_media_radar.h"
#include "spark/features/spark_power_tools.h"
#include "spark/plugins/spark_plugin_engine.h"
#include "spark/spark_host.h"
#include "spark/spark_runtime.h"
#include "spark/spark_settings.h"
#include "spark/ui/plugin_settings_box.h"
#include "spark/ui/revisions_box.h"
#include "spark/ui/spark_batch3_ui.h"
#include "spark/ui/spark_power_boxes.h"
#include "spark/ui/spark_settings_box.h"

#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QTimer>
#include <QtGui/QClipboard>
#include <QtGui/QGuiApplication>

#include <algorithm>
#include <functional>
#include <map>
#include <utility>
#include <vector>

#if defined(SPARK_DESKTOP_BUILD)
#include "api/api_common.h"
#include "api/api_sending.h"
#include "apiwrap.h"
#include "base/unixtime.h"
#include "base/weak_ptr.h"
#include "boxes/abstract_box.h"
#include "core/application.h"
#include "data/data_chat_participant_status.h"
#include "data/data_document.h"
#include "data/data_document_media.h"
#include "data/data_forum_topic.h"
#include "data/data_groups.h"
#include "data/data_media_types.h"
#include "data/data_peer.h"
#include "data/data_photo.h"
#include "data/data_saved_sublist.h"
#include "data/data_session.h"
#include "data/data_user.h"
#include "history/history.h"
#include "history/history_item.h"
#include "history/history_item_components.h"
#include "history/history_item_text.h"
#include "main/main_session.h"
#include "settings/settings_common.h"
#include "ui/layers/generic_box.h"
#include "ui/text/format_values.h"
#include "ui/text/text_entity.h"
#include "ui/toast/toast.h"
#include "ui/ui_utility.h"
#include "ui/vertical_list.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/widgets/labels.h"
#include "ui/widgets/popup_menu.h"
#include "ui/wrap/slide_wrap.h"
#include "ui/wrap/vertical_layout.h"
#include "window/window_controller.h"
#include "window/window_session_controller.h"
#include <rpl/variable.h>
#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_settings.h"
#include "styles/style_widgets.h"
#else
#include <QtWidgets/QApplication>
#include <QtWidgets/QDialog>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QListWidget>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QTextBrowser>
#include <QtWidgets/QVBoxLayout>
#endif

namespace Spark::Ui {
namespace {

constexpr auto kSearchLimit = 20;
constexpr auto kDigestLimit = 40;
constexpr auto kDebounceMs = 180;

[[nodiscard]] QString EffectiveTargetLanguage() {
	const auto configured = SparkSettings::aiTargetLanguage().trimmed();
	return configured.isEmpty() ? QStringLiteral("English") : configured;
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

[[nodiscard]] QString GhostLabel(const GhostEntry &entry) {
	return QStringLiteral("%1: %2").arg(
		QString::fromUtf8(entry.label),
		SparkSettings::ghostEnabled(entry.mode)
			? QStringLiteral("ON")
			: QStringLiteral("OFF"));
}

#if defined(SPARK_DESKTOP_BUILD)

constexpr const char *kAiLanguages[] = {
	"Russian",
	"English",
	"German",
	"Spanish",
	"French",
	"Chinese",
	"Ukrainian",
};

[[nodiscard]] Window::Controller *ResolveWindowController(QWidget *widget) {
	if (widget) {
		if (const auto found = Core::App().findWindow(widget)) {
			return found;
		}
	}
	return Core::App().activeWindow();
}

[[nodiscard]] Window::SessionController *ResolveSessionController(
		QWidget *widget) {
	const auto window = ResolveWindowController(widget);
	return window ? window->sessionController() : nullptr;
}

[[nodiscard]] Window::SessionController *ResolveWindowSessionController(
		QWidget *parent,
		AccountId accountId) {
	if (!Core::IsAppLaunched()) {
		return nullptr;
	}
	if (parent) {
		if (const auto window = Core::App().findWindow(parent)) {
			if (const auto sc = window->sessionController()) {
				return sc;
			}
		}
	}
	if (accountId != 0 && hasHost(accountId)) {
		if (const auto mainWin = host(accountId).mainWindow()) {
			if (const auto window = Core::App().findWindow(mainWin)) {
				if (const auto sc = window->sessionController()) {
					return sc;
				}
			}
		}
	}
	if (const auto active = Core::App().activeWindow()) {
		return active->sessionController();
	}
	return nullptr;
}

[[nodiscard]] bool HasMathOperator(const QString &query) {
	for (const auto ch : query) {
		if (ch == QLatin1Char('+')
			|| ch == QLatin1Char('-')
			|| ch == QLatin1Char('*')
			|| ch == QLatin1Char('/')
			|| ch == QLatin1Char('^')
			|| ch == QLatin1Char('(')
			|| ch == QLatin1Char(')')) {
			return true;
		}
	}
	return false;
}

[[nodiscard]] MathEvalResult EvaluatePaletteMath(const QString &rawQuery) {
	const auto trimmed = rawQuery.trimmed();
	if (trimmed.isEmpty()) {
		return {};
	}
	if (trimmed.startsWith(QLatin1Char('='))) {
		const auto expr = trimmed.mid(1).trimmed();
		return expr.isEmpty()
			? MathEvalResult{}
			: PowerTools::evaluateMathExpression(expr);
	}
	if (HasMathOperator(trimmed)) {
		return PowerTools::evaluateMathExpression(trimmed);
	}
	return {};
}

enum class PaletteQuickActionKind {
	Bookmarks,
	SpamAndShadowban,
	MathEvaluator,
	DeviceModel,
	BackupRestore,
	RadarFeed,
	AudioMiniPlayer,
	AppearanceMaterial,
	TileTwoPanes,
	TileThreePanes,
};

struct PaletteQuickAction {
	PaletteQuickActionKind kind;
	const char *title;
	std::initializer_list<const char*> keywords;
};

constexpr PaletteQuickAction kPaletteQuickActions[] = {
	{
		PaletteQuickActionKind::Bookmarks,
		"Local Bookmarks (★)",
		{ "bookmark", "bookmarks", "star", "saved" },
	},
	{
		PaletteQuickActionKind::SpamAndShadowban,
		"Manage Shadowbans & Spam Rules",
		{ "filter", "filters", "shadowban", "spam", "rule", "rules" },
	},
	{
		PaletteQuickActionKind::MathEvaluator,
		"Math & Expression Evaluator",
		{ "math", "calc", "calculator", "eval", "expression" },
	},
	{
		PaletteQuickActionKind::DeviceModel,
		"Session Device Name",
		{ "device", "model", "session" },
	},
	{
		PaletteQuickActionKind::BackupRestore,
		"Backup & Restore (.sparkbackup.json)",
		{ "backup", "restore", "export", "import", "json" },
	},
	{
		PaletteQuickActionKind::RadarFeed,
		"Mention & Keyword Radar",
		{ "radar", "mention", "mentions", "keyword" },
	},
	{
		PaletteQuickActionKind::AudioMiniPlayer,
		"Toggle Floating Audio Mini-Player",
		{ "mini", "player", "audio", "music", "voice" },
	},
	{
		PaletteQuickActionKind::AppearanceMaterial,
		"Window Material & Monospace Font",
		{ "mica", "acrylic", "material", "backdrop", "font", "mono", "monospace" },
	},
	{
		PaletteQuickActionKind::TileTwoPanes,
		"Tile Chat Windows (2-Pane Split)",
		{ "tile", "split", "pane", "2-pane" },
	},
	{
		PaletteQuickActionKind::TileThreePanes,
		"Tile Chat Windows (3-Pane Split)",
		{ "tile", "split", "pane", "3-pane" },
	},
};

[[nodiscard]] bool MatchesQuickAction(
		const PaletteQuickAction &entry,
		const QString &trimmedQuery) {
	if (trimmedQuery.isEmpty()) {
		return true;
	}
	const auto lower = trimmedQuery.toLower();
	if (lower.size() < 2) {
		return false;
	}
	for (const auto *raw : entry.keywords) {
		const auto kw = QString::fromUtf8(raw);
		if (kw.contains(lower) || lower.contains(kw)) {
			return true;
		}
	}
	return false;
}

[[nodiscard]] AccountId ResolveAccountForWidget(QWidget *widget) {
	if (const auto window = ResolveWindowController(widget)) {
		if (const auto session = window->maybeSession()) {
			return static_cast<AccountId>(session->userId().bare);
		}
	}
	return host().activeAccountId();
}

void ShowBoxOnWidget(
		QWidget *parent,
		object_ptr<::Ui::BoxContent> content) {
	if (const auto sessionController = ResolveSessionController(parent)) {
		sessionController->show(
			std::move(content),
			::Ui::LayerOption::KeepOther);
	} else if (const auto window = ResolveWindowController(parent)) {
		window->show(std::move(content), ::Ui::LayerOption::KeepOther);
	} else {
		::Ui::show(std::move(content), ::Ui::LayerOption::KeepOther);
	}
}

using StreamStarter = Fn<Ai::RequestHandle(Ai::TextDone, Ai::TokenDone)>;

void ShowSparkStreamingBox(
		Window::SessionController *controller,
		QWidget *fallbackParent,
		const QString &title,
		const QString &initialPlaceholder,
		StreamStarter startRequest,
		const QString &applyButtonLabel = {},
		Fn<void(QString)> applyAction = nullptr) {
	if (SparkSettings::streamerMode() || !startRequest) {
		return;
	}
	auto box = Box([=](not_null<::Ui::GenericBox*> box) {
		struct StreamState {
			QString accumulated;
			QString finalResult;
			Ai::RequestHandle request;
			bool finished = false;
			~StreamState() {
				Ai::Engine::cancel(request);
			}
		};
		const auto state = box->lifetime().make_state<StreamState>();

		box->setTitle(rpl::single(title));
		box->setWidth(st::boxWideWidth);
		box->showLoading(true);

		const auto output = box->addRow(
			object_ptr<::Ui::FlatLabel>(
				box,
				initialPlaceholder,
				st::boxLabel));
		output->setSelectable(true);
		output->setDoubleClickSelectsParagraph(true);

		box->addLeftButton(rpl::single(u"Copy"_q), [=] {
			const auto textToCopy = (!state->finalResult.isEmpty()
				? state->finalResult
				: state->accumulated).trimmed();
			if (textToCopy.isEmpty()) {
				box->showToast(u"Nothing to copy yet."_q);
				return;
			}
			QGuiApplication::clipboard()->setText(textToCopy);
			box->showToast(u"Copied to clipboard."_q);
		});

		if (applyAction && !applyButtonLabel.isEmpty()) {
			box->addButton(rpl::single(applyButtonLabel), [=] {
				const auto generated = (!state->finalResult.isEmpty()
					? state->finalResult
					: state->accumulated).trimmed();
				if (generated.isEmpty()) {
					box->showToast(u"Wait for Spark AI to finish generating."_q);
					return;
				}
				applyAction(generated);
				box->closeBox();
			});
		}

		box->addButton(rpl::single(u"Close"_q), [=] {
			box->closeBox();
		});

		state->request = startRequest(
			[=](QString text, QString error) {
				crl::on_main(box, [=] {
					state->finished = true;
					box->showLoading(false);
					if (!error.isEmpty()) {
						output->setText(error);
						return;
					}
					state->finalResult = text.trimmed();
					const auto shown = !state->finalResult.isEmpty()
						? state->finalResult
						: state->accumulated.trimmed();
					output->setText(shown.isEmpty()
						? u"No output returned."_q
						: shown);
				});
			},
			[=](QString chunk) {
				crl::on_main(box, [=] {
					if (state->finished || chunk.isEmpty()) {
						return;
					}
					state->accumulated += chunk;
					const auto live = state->accumulated.trimmed();
					if (!live.isEmpty()) {
						output->setText(live);
					}
				});
			});
	});

	if (controller) {
		controller->show(std::move(box), ::Ui::LayerOption::KeepOther);
	} else {
		ShowBoxOnWidget(fallbackParent, std::move(box));
	}
}

void ShowStaticTextBox(
		QWidget *parent,
		const QString &title,
		const QString &text,
		const QString &applyButtonLabel = {},
		Fn<void(QString)> applyAction = nullptr) {
	if (SparkSettings::streamerMode()) {
		return;
	}
	auto box = Box([=](not_null<::Ui::GenericBox*> box) {
		box->setTitle(rpl::single(title));
		box->setWidth(st::boxWideWidth);

		const auto output = box->addRow(
			object_ptr<::Ui::FlatLabel>(box, text, st::boxLabel));
		output->setSelectable(true);
		output->setDoubleClickSelectsParagraph(true);

		box->addLeftButton(rpl::single(u"Copy"_q), [=] {
			if (text.trimmed().isEmpty()) {
				return;
			}
			QGuiApplication::clipboard()->setText(text);
			box->showToast(u"Copied to clipboard."_q);
		});

		if (applyAction && !applyButtonLabel.isEmpty()) {
			box->addButton(rpl::single(applyButtonLabel), [=] {
				applyAction(text);
				box->closeBox();
			});
		}

		box->addButton(rpl::single(u"Close"_q), [=] {
			box->closeBox();
		});
	});
	ShowBoxOnWidget(parent, std::move(box));
}

void ShowAskSparkAiBox(
		not_null<Window::SessionController*> controller,
		Fn<QString()> readDraft,
		Fn<void(QString)> applyDraft) {
	if (SparkSettings::streamerMode()) {
		return;
	}
	const auto accountId = static_cast<AccountId>(
		controller->session().userId().bare);
	const auto controllerWeak = base::make_weak(controller.get());

	controller->show(Box([=](not_null<::Ui::GenericBox*> box) {
		struct AskState {
			QString accumulated;
			QString finalResult;
			Ai::RequestHandle request;
			bool running = false;
			~AskState() {
				Ai::Engine::cancel(request);
			}
		};
		const auto state = box->lifetime().make_state<AskState>();

		box->setTitle(rpl::single(u"Ask Spark AI"_q));
		box->setWidth(st::boxWideWidth);

		const auto promptInput = box->addRow(
			object_ptr<::Ui::InputField>(
				box,
				st::defaultInputField,
				::Ui::InputField::Mode::MultiLine,
				rpl::single(u"Ask anything or describe what to write..."_q),
				QString()));
		box->addSkip(st::boxLittleSkip);

		const auto output = box->addRow(
			object_ptr<::Ui::FlatLabel>(
				box,
				u"Enter a prompt above and click Generate."_q,
				st::boxLabel));
		output->setSelectable(true);
		output->setDoubleClickSelectsParagraph(true);

		const auto runPrompt = [=] {
			const auto userPrompt = promptInput->getLastText().trimmed();
			if (userPrompt.isEmpty()) {
				box->showToast(u"Enter a prompt first."_q);
				promptInput->setFocusFast();
				return;
			}
			Ai::Engine::cancel(state->request);
			state->accumulated.clear();
			state->finalResult.clear();
			state->running = true;
			box->showLoading(true);
			output->setText(u"Generating locally..."_q);

			const auto draftContext = readDraft ? readDraft().trimmed() : QString();
			auto fullUserPrompt = userPrompt;
			if (!draftContext.isEmpty()) {
				fullUserPrompt = u"%1\n\nCurrent chat draft (if relevant):\n%2"_q
					.arg(userPrompt, draftContext);
			}

			state->request = Ai::Engine::instance().requestPrompt(
				accountId,
				u"You are Spark AI, a concise, helpful on-device assistant inside Telegram Desktop. Answer directly and clearly without filler."_q,
				std::move(fullUserPrompt),
				[=](QString text, QString error) {
					crl::on_main(box, [=] {
						state->running = false;
						box->showLoading(false);
						if (!error.isEmpty()) {
							output->setText(error);
							return;
						}
						state->finalResult = text.trimmed();
						const auto shown = !state->finalResult.isEmpty()
							? state->finalResult
							: state->accumulated.trimmed();
						output->setText(shown.isEmpty()
							? u"No output returned."_q
							: shown);
					});
				},
				[=](QString chunk) {
					crl::on_main(box, [=] {
						if (!state->running || chunk.isEmpty()) {
							return;
						}
						state->accumulated += chunk;
						const auto live = state->accumulated.trimmed();
						if (!live.isEmpty()) {
							output->setText(live);
						}
					});
				});
		};

		promptInput->submits(
		) | rpl::on_next([=](Qt::KeyboardModifiers) {
			runPrompt();
		}, box->lifetime());

		box->setFocusCallback([=] {
			promptInput->setFocusFast();
		});

		box->addLeftButton(rpl::single(u"Copy"_q), [=] {
			const auto textToCopy = (!state->finalResult.isEmpty()
				? state->finalResult
				: state->accumulated).trimmed();
			if (textToCopy.isEmpty()) {
				box->showToast(u"Nothing to copy yet."_q);
				return;
			}
			QGuiApplication::clipboard()->setText(textToCopy);
			box->showToast(u"Copied to clipboard."_q);
		});

		box->addButton(rpl::single(u"Generate"_q), runPrompt);

		if (applyDraft) {
			box->addButton(rpl::single(u"Insert into Draft"_q), [=] {
				const auto generated = (!state->finalResult.isEmpty()
					? state->finalResult
					: state->accumulated).trimmed();
				if (generated.isEmpty()) {
					box->showToast(u"Generate a response first."_q);
					return;
				}
				const auto existing = readDraft ? readDraft() : QString();
				applyDraft(existing.trimmed().isEmpty()
					? generated
					: (existing + u"\n"_q + generated));
				if (const auto strong = controllerWeak.get()) {
					strong->showToast(u"Inserted into draft."_q);
				}
				box->closeBox();
			});
		}

		box->addButton(rpl::single(u"Close"_q), [=] {
			box->closeBox();
		});
	}), ::Ui::LayerOption::KeepOther);
}

[[nodiscard]] QString DocumentExtensionHint(not_null<DocumentData*> document) {
	const auto suffix = QFileInfo(document->filename()).suffix().trimmed().toLower();
	if (!suffix.isEmpty()) {
		return suffix;
	}
	const auto mime = document->mimeString().trimmed().toLower();
	if (mime.contains(u"ogg"_q) || mime.contains(u"opus"_q)) {
		return u"ogg"_q;
	} else if (mime.contains(u"mp4"_q) || mime.contains(u"m4a"_q)) {
		return u"mp4"_q;
	} else if (mime.contains(u"mpeg"_q) || mime.contains(u"mp3"_q)) {
		return u"mp3"_q;
	} else if (mime.contains(u"webm"_q)) {
		return u"webm"_q;
	} else if (mime.contains(u"wav"_q)) {
		return u"wav"_q;
	}
	return document->isVideoMessage() ? u"mp4"_q : u"ogg"_q;
}

[[nodiscard]] QString FormatDcWithRegion(int32 dcId) {
	switch (dcId) {
	case 1: return u"DC1 (Miami)"_q;
	case 2: return u"DC2 (Amsterdam)"_q;
	case 3: return u"DC3 (Miami)"_q;
	case 4: return u"DC4 (Amsterdam)"_q;
	case 5: return u"DC5 (Singapore)"_q;
	default:
		return (dcId > 0) ? u"DC%1"_q.arg(dcId) : u"Unknown"_q;
	}
}

[[nodiscard]] int32 ExtractDownloadLocationDc(const DownloadLocation &loc) {
	if (const auto storage = std::get_if<StorageFileLocation>(&loc.data)) {
		return storage->dcId();
	}
	return 0;
}

[[nodiscard]] QString EntityTypeName(EntityType type) {
	switch (type) {
	case EntityType::Url: return u"Url"_q;
	case EntityType::CustomUrl: return u"CustomUrl"_q;
	case EntityType::Email: return u"Email"_q;
	case EntityType::Hashtag: return u"Hashtag"_q;
	case EntityType::Cashtag: return u"Cashtag"_q;
	case EntityType::Mention: return u"Mention"_q;
	case EntityType::MentionName: return u"MentionName"_q;
	case EntityType::CustomEmoji: return u"CustomEmoji"_q;
	case EntityType::BotCommand: return u"BotCommand"_q;
	case EntityType::MediaTimestamp: return u"MediaTimestamp"_q;
	case EntityType::Colorized: return u"Colorized"_q;
	case EntityType::Phone: return u"Phone"_q;
	case EntityType::BankCard: return u"BankCard"_q;
	case EntityType::TonAddress: return u"TonAddress"_q;
	case EntityType::Bold: return u"Bold"_q;
	case EntityType::Semibold: return u"Semibold"_q;
	case EntityType::Italic: return u"Italic"_q;
	case EntityType::Underline: return u"Underline"_q;
	case EntityType::StrikeOut: return u"StrikeOut"_q;
	case EntityType::Code: return u"Code"_q;
	case EntityType::Pre: return u"Pre"_q;
	case EntityType::Blockquote: return u"Blockquote"_q;
	case EntityType::Spoiler: return u"Spoiler"_q;
	case EntityType::Subscript: return u"Subscript"_q;
	case EntityType::Superscript: return u"Superscript"_q;
	case EntityType::Marked: return u"Marked"_q;
	case EntityType::FormattedDate: return u"FormattedDate"_q;
	case EntityType::Invalid: break;
	}
	return u"Other"_q;
}

[[nodiscard]] QString FormatTimestampValue(TimeId unixTime) {
	if (unixTime <= 0) {
		return {};
	}
	const auto parsed = base::unixtime::parse(unixTime);
	return u"%1 (unix: %2)"_q
		.arg(parsed.toString(u"yyyy-MM-dd HH:mm:ss"_q))
		.arg(unixTime);
}

[[nodiscard]] QString ExtractMessageOrGroupText(not_null<HistoryItem*> item) {
	const auto direct = item->originalText().text.trimmed();
	if (!direct.isEmpty()) {
		return direct;
	}
	if (const auto group = item->history()->owner().groups().find(item)) {
		const auto groupText = ::HistoryGroupText(group).rich.text.trimmed();
		if (!groupText.isEmpty()) {
			return groupText;
		}
	}
	return {};
}

#else

void TextResult(QWidget *parent, const QString &title, const QString &text) {
	if (!parent) {
		return;
	}
	const auto box = new QDialog(parent);
	box->setAttribute(Qt::WA_DeleteOnClose);
	box->setProperty("sparkSensitiveOverlay", true);
	box->setWindowTitle(title);
	box->resize(parent->size());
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

#endif

void DraftResult(
		QPointer<QWidget> window,
		AccountId accountId,
		PeerId peerId,
		TopicRootId topicRootId,
		QString original,
		QString result,
		QString error) {
	if (!hasHost(accountId) || SparkSettings::streamerMode()) {
		return;
	}
	auto &owner = host(accountId);
	if (!error.isEmpty()) {
		owner.showToast(error);
		return;
	}
	if (owner.activePeerId() == peerId
		&& owner.activeTopicRootId() == topicRootId
		&& owner.composerText() == original) {
		owner.setComposerText(result);
		if (owner.composerText() == result) {
			owner.showToast(QStringLiteral("Draft updated by Spark AI."));
			return;
		}
	}
#if defined(SPARK_DESKTOP_BUILD)
	ShowStaticTextBox(
		window ? window.data() : owner.mainWindow(),
		u"Spark AI Draft Result"_q,
		result,
		u"Replace Draft"_q,
		[accountId](QString updated) {
			if (hasHost(accountId)) {
				host(accountId).setComposerText(updated);
			}
		});
#else
	TextResult(
		window ? window.data() : owner.mainWindow(),
		QStringLiteral("Spark local AI — draft preserved"),
		result);
#endif
}

} // namespace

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
#if defined(SPARK_DESKTOP_BUILD)
		CommandPaletteBox::Show(
			_mainWindow,
			ResolveAccountForWidget(_mainWindow));
#else
		CommandPaletteBox::Show(_mainWindow);
#endif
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
#if defined(SPARK_DESKTOP_BUILD)
	const auto accountId = ResolveAccountForWidget(_mainWindow);
#else
	const auto accountId = host().activeAccountId();
#endif
	if (!accountId || !hasHost(accountId)) {
		return;
	}
	auto &owner = host(accountId);
	const auto peerId = owner.activePeerId();
	const auto topic = owner.activeTopicRootId();
	const auto original = owner.composerText();
	if (original.trimmed().isEmpty()) {
		return;
	}
	Ai::Engine::cancel(_composerRequest);
#if defined(SPARK_DESKTOP_BUILD)
	if (const auto controller = ResolveSessionController(_mainWindow)) {
		const auto targetLang = EffectiveTargetLanguage();
		ShowSparkStreamingBox(
			controller,
			_mainWindow,
			u"Translate Draft to %1"_q.arg(targetLang),
			u"Translating draft locally..."_q,
			[=](Ai::TextDone done, Ai::TokenDone token) {
				return Ai::Engine::instance().requestTranslation(
					accountId,
					original,
					targetLang,
					std::move(done),
					std::move(token));
			},
			u"Replace Draft"_q,
			[accountId](QString updated) {
				if (hasHost(accountId)) {
					host(accountId).setComposerText(updated);
					host(accountId).showToast(u"Draft replaced."_q);
				}
			});
		return;
	}
#endif
	const auto window = _mainWindow;
	_composerRequest = Ai::Engine::instance().requestTranslation(
		accountId,
		original,
		EffectiveTargetLanguage(),
		[window, accountId, peerId, topic, original](
				QString result,
				QString error) {
			DraftResult(
				window,
				accountId,
				peerId,
				topic,
				original,
				std::move(result),
				std::move(error));
		});
	owner.showToast(QStringLiteral("Local translation started."));
}

void StreamerModeController::rewriteDraft() {
	if (streamerActive() || !_mainWindow) {
		return;
	}
#if defined(SPARK_DESKTOP_BUILD)
	const auto accountId = ResolveAccountForWidget(_mainWindow);
#else
	const auto accountId = host().activeAccountId();
#endif
	if (!accountId || !hasHost(accountId)) {
		return;
	}
	auto &owner = host(accountId);
	const auto peerId = owner.activePeerId();
	const auto topic = owner.activeTopicRootId();
	const auto original = owner.composerText();
	if (original.trimmed().isEmpty()) {
		return;
	}
	Ai::Engine::cancel(_composerRequest);
#if defined(SPARK_DESKTOP_BUILD)
	if (const auto controller = ResolveSessionController(_mainWindow)) {
		ShowSparkStreamingBox(
			controller,
			_mainWindow,
			u"Rewrite Draft"_q,
			u"Rewriting draft locally..."_q,
			[=](Ai::TextDone done, Ai::TokenDone token) {
				return Ai::Engine::instance().requestRewrite(
					accountId,
					original,
					u"clear and professional"_q,
					std::move(done),
					std::move(token));
			},
			u"Replace Draft"_q,
			[accountId](QString updated) {
				if (hasHost(accountId)) {
					host(accountId).setComposerText(updated);
					host(accountId).showToast(u"Draft replaced."_q);
				}
			});
		return;
	}
#endif
	const auto window = _mainWindow;
	_composerRequest = Ai::Engine::instance().requestRewrite(
		accountId,
		original,
		QStringLiteral("clear and professional"),
		[window, accountId, peerId, topic, original](
				QString result,
				QString error) {
			DraftResult(
				window,
				accountId,
				peerId,
				topic,
				original,
				std::move(result),
				std::move(error));
		});
	owner.showToast(QStringLiteral("Local rewrite started."));
}

void registerSparkHotkeys(QWidget *mainWindow) {
	if (!mainWindow || mainWindow->property("sparkHotkeysInstalled").toBool()) {
		return;
	}
	mainWindow->setProperty("sparkHotkeysInstalled", true);
	const auto controller = new StreamerModeController(mainWindow);
	const auto bind = [&](
			const QString &keys,
			void (StreamerModeController::*action)()) {
		const auto shortcut = new QShortcut(QKeySequence(keys), mainWindow);
		shortcut->setContext(Qt::WindowShortcut);
		QObject::connect(
			shortcut,
			&QShortcut::activated,
			controller,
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
	rpl::variable<QString> mathText;
	QString mathValue;
	::Ui::SlideWrap<::Ui::VerticalLayout> *mathWrap = nullptr;
	Fn<void(const QString &)> updateMath;
	rpl::variable<QString> hint{
		u"Quick actions & local search"_q
	};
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
#if defined(SPARK_DESKTOP_BUILD)
	if (_d && _d->updateMath) {
		_d->updateMath(_query);
	}
#endif
	if (_query.isEmpty()
		|| _query.startsWith(QLatin1Char('/'))
		|| _query.startsWith(QLatin1Char('='))) {
		applyHits({}, {});
		return;
	}
	applyHits({}, {});
	const auto guard = QPointer<CommandPaletteBox>(this);
	const auto expected = _query;
	_searchRequest = Ai::Engine::instance().requestSearch(
		_accountId,
		expected,
		kSearchLimit,
		0,
		[guard, expected](QVector<SearchHit> hits, QString error) {
			if (guard && guard->_query == expected) {
				guard->applyHits(hits, error);
			}
		});
}

void CommandPaletteBox::digest() {
	Ai::Engine::cancel(_digestRequest);
	if (!_accountId || !hasHost(_accountId) || SparkSettings::streamerMode()) {
		return;
	}
	auto &owner = host(_accountId);
	const auto peerId = owner.activePeerId();
	if (!peerId) {
#if defined(SPARK_DESKTOP_BUILD)
		showToast(u"Open a chat first to summarize messages."_q);
#else
		owner.showToast(QStringLiteral("Open a chat first to summarize messages."));
#endif
		return;
	}
	const auto unread = owner.unreadSnapshots(
		peerId,
		owner.activeTopicRootId(),
		kDigestLimit);
	if (unread.isEmpty()) {
#if defined(SPARK_DESKTOP_BUILD)
		showToast(u"No messages loaded in this chat yet to summarize."_q);
#else
		owner.showToast(QStringLiteral("No messages loaded in this chat yet to summarize."));
#endif
		return;
	}

	const auto guard = QPointer<CommandPaletteBox>(this);
	const auto account = _accountId;

	QVector<SearchHit> citations;
	citations.reserve(unread.size());
	for (const auto &message : unread) {
		SearchHit hit;
		hit.accountId = account;
		hit.peerId = message.peerId;
		hit.msgId = message.msgId;
		hit.topicRootId = message.topicRootId;
		hit.textPlain = QStringLiteral("Msg %1: %2")
			.arg(message.msgId)
			.arg(message.textPlain.simplified().left(100));
		citations.push_back(std::move(hit));
	}
	applyHits(citations, {});

#if defined(SPARK_DESKTOP_BUILD)
	ShowSparkStreamingBox(
		ResolveSessionController(this),
		owner.mainWindow(),
		u"Chat Summary"_q,
		u"Summarizing chat messages locally..."_q,
		[=](Ai::TextDone done, Ai::TokenDone token) {
			return Ai::Engine::instance().requestDigest(
				account,
				unread,
				kDigestLimit,
				std::move(done),
				std::move(token));
		});
#else
	_digestRequest = Ai::Engine::instance().requestDigest(
		account,
		unread,
		kDigestLimit,
		[guard, account](QString text, QString error) {
			if (!guard || !hasHost(account) || SparkSettings::streamerMode()) {
				return;
			}
			if (!error.isEmpty()) {
				host(account).showToast(error);
				return;
			}
			TextResult(
				host(account).mainWindow(),
				QStringLiteral("Spark local digest"),
				text);
		});
#endif
}

#if defined(SPARK_DESKTOP_BUILD)
CommandPaletteBox::CommandPaletteBox(QWidget *parent, AccountId accountId)
: _accountId(accountId ? accountId : ResolveAccountForWidget(parent)) {
}

void CommandPaletteBox::Show(QWidget *parent) {
	Show(parent, ResolveAccountForWidget(parent));
}

void CommandPaletteBox::Show(QWidget *parent, AccountId accountId) {
	if (SparkSettings::streamerMode()) {
		return;
	}
	const auto resolved = accountId
		? accountId
		: ResolveAccountForWidget(parent);
	ShowBoxOnWidget(parent, Box<CommandPaletteBox>(resolved));
}

void CommandPaletteBox::prepare() {
	setTitle(rpl::single(u"Spark Command Palette"_q));
	setDimensions(st::boxWideWidth * 2, st::boxMaxListHeight);
	_d = std::make_unique<DesktopPrivate>();
	auto content = object_ptr<::Ui::VerticalLayout>(this);
	const auto layout = content.data();
	const auto input = layout->add(
		object_ptr<::Ui::InputField>(
			this,
			st::defaultInputField,
			rpl::single(u"Search messages, type = for math, or filter actions..."_q),
			QString()),
		st::boxRowPadding);
	::Ui::PostponeCall(this, [=] {
		input->setFocusFast();
	});

	{
		auto mathInner = object_ptr<::Ui::VerticalLayout>(layout);
		Settings::AddButtonWithLabel(
			mathInner.data(),
			_d->mathText.value(),
			rpl::single(u"copy"_q),
			st::defaultSettingsButton
		)->setClickedCallback([this] {
			if (!_d || _d->mathValue.isEmpty()) {
				return;
			}
			QGuiApplication::clipboard()->setText(_d->mathValue);
			showToast(u"Copied \"%1\" to clipboard."_q.arg(_d->mathValue));
		});
		auto mathWrap = object_ptr<::Ui::SlideWrap<::Ui::VerticalLayout>>(
			layout,
			std::move(mathInner));
		_d->mathWrap = mathWrap.data();
		layout->add(std::move(mathWrap));
		_d->mathWrap->toggle(false, anim::type::instant);

		_d->updateMath = [this](const QString &rawQuery) {
			if (!_d || !_d->mathWrap) {
				return;
			}
			const auto mathRes = EvaluatePaletteMath(rawQuery);
			if (mathRes.ok) {
				_d->mathValue = mathRes.formatted;
				_d->mathText = u"= %1 (Click to Copy)"_q.arg(
					mathRes.formatted);
				_d->mathWrap->toggle(true, anim::type::instant);
			} else {
				_d->mathValue.clear();
				_d->mathWrap->toggle(false, anim::type::instant);
			}
		};
	}

	Settings::AddButtonWithLabel(
		layout,
		rpl::single(u"Summarize Chat / Unread"_q),
		rpl::single(u"local AI"_q),
		st::defaultSettingsButton
	)->setClickedCallback([this] {
		digest();
	});

	Settings::AddButtonWithLabel(
		layout,
		rpl::single(u"Spark Settings"_q),
		rpl::single(u"privacy, local AI, customization"_q),
		st::defaultSettingsButton
	)->setClickedCallback([this] {
		const auto parentWindow = hasHost(_accountId)
			? host(_accountId).mainWindow()
			: nullptr;
		if (const auto controller = ResolveSessionController(
				parentWindow ? parentWindow : this)) {
			closeBox();
			controller->showSettings(SparkSettingsId());
		} else {
			SparkSettingsBox::Show(parentWindow, _accountId);
		}
	});

	Settings::AddButtonWithLabel(
		layout,
		rpl::single(u"Plugin Settings"_q),
		rpl::single(u"Python plugins"_q),
		st::defaultSettingsButton
	)->setClickedCallback([this] {
		ShowPluginManager(
			hasHost(_accountId) ? host(_accountId).mainWindow() : nullptr,
			_accountId);
	});

	for (const auto &entry : kGhosts) {
		const auto labelState = _d->lifetime.make_state<rpl::variable<QString>>(
			GhostLabel(entry));
		const auto button = Settings::AddButtonWithLabel(
			layout,
			labelState->value(),
			rpl::single(u"toggle"_q),
			st::defaultSettingsButton);
		button->setClickedCallback([this, entry, labelState] {
			auto mask = SparkSettings::ghostSubModes();
			ghostSet(mask, entry.mode, !ghostHas(mask, entry.mode));
			SparkSettings::setGhostSubModes(mask);
			*labelState = GhostLabel(entry);
			_d->hint = u"Ghost preference updated."_q;
		});
	}

	::Ui::AddSubsectionTitle(layout, _d->hint.value());
	for (auto i = 0; i < kSearchLimit; ++i) {
		auto row = std::make_unique<DesktopPrivate::Row>();
		auto inner = object_ptr<::Ui::VerticalLayout>(layout);
		Settings::AddButtonWithLabel(
			inner.data(),
			row->text.value(),
			rpl::single(QString()),
			st::defaultSettingsButton
		)->setClickedCallback([this, i] {
			const auto &row = _d->rows[static_cast<std::size_t>(i)];
			if (row->action) {
				row->action();
			}
		});
		auto wrap = object_ptr<::Ui::SlideWrap<::Ui::VerticalLayout>>(
			layout,
			std::move(inner));
		row->wrap = wrap.data();
		layout->add(std::move(wrap));
		row->wrap->toggle(false, anim::type::instant);
		_d->rows.push_back(std::move(row));
	}

	addButton(rpl::single(u"Close"_q), [this] {
		closeBox();
	});

	_debounce = new QTimer(this);
	_debounce->setSingleShot(true);
	_debounce->setInterval(kDebounceMs);
	QObject::connect(_debounce, &QTimer::timeout, this, [this, input] {
		search(input->getLastText());
	});
	_d->lifetime.add(input->changes().start([this, input] {
		Ai::Engine::cancel(_searchRequest);
		if (_d && _d->updateMath) {
			_d->updateMath(input->getLastText());
		}
		_debounce->start();
	}, [] {}, [] {}));
	applyHits({}, {});
	setInnerWidget(std::move(content));
}

void CommandPaletteBox::applyHits(
		const QVector<SearchHit> &hits,
		const QString &error) {
	if (!_d) {
		return;
	}
	struct RowEntry {
		QString text;
		std::function<void()> action;
	};
	std::vector<RowEntry> entries;
	entries.reserve(_d->rows.size());

	for (const auto &quick : kPaletteQuickActions) {
		if (!MatchesQuickAction(quick, _query)) {
			continue;
		}
		const auto kind = quick.kind;
		const auto title = QString::fromUtf8(quick.title);
		const auto exprSeed = (_query.startsWith(QLatin1Char('='))
			? _query.mid(1).trimmed()
			: EvaluatePaletteMath(_query).ok
			? _query
			: QString());
		entries.push_back({
			.text = u"[Action] %1"_q.arg(title),
			.action = [this, kind, exprSeed] {
				if (kind == PaletteQuickActionKind::AudioMiniPlayer) {
					closeBox();
					ToggleAudioMiniPlayer();
					return;
				}
				const auto controller = ResolveWindowSessionController(
					this,
					_accountId);
				if (!controller) {
					showToast(u"Sign in to an account first."_q);
					return;
				}
				closeBox();
				switch (kind) {
				case PaletteQuickActionKind::Bookmarks:
					ShowLocalBookmarksBox(controller);
					break;
				case PaletteQuickActionKind::SpamAndShadowban:
					ShowSpamAndShadowbanBox(controller);
					break;
				case PaletteQuickActionKind::MathEvaluator:
					ShowMathEvaluatorBox(controller, exprSeed);
					break;
				case PaletteQuickActionKind::DeviceModel:
					ShowDeviceModelBox(controller);
					break;
				case PaletteQuickActionKind::BackupRestore:
					ShowBackupRestoreBox(controller);
					break;
				case PaletteQuickActionKind::RadarFeed:
					ShowRadarFeedBox(controller);
					break;
				case PaletteQuickActionKind::AudioMiniPlayer:
					ToggleAudioMiniPlayer();
					break;
				case PaletteQuickActionKind::AppearanceMaterial:
					ShowAppearanceMaterialAndMonoBox(controller);
					break;
				case PaletteQuickActionKind::TileTwoPanes:
					TileSparkWindows(controller, 2);
					break;
				case PaletteQuickActionKind::TileThreePanes:
					TileSparkWindows(controller, 3);
					break;
				}
			},
		});
	}
	const auto quickCount = static_cast<int>(entries.size());

	auto hitCount = 0;
	for (const auto &hit : hits) {
		if (hit.accountId != _accountId) {
			continue;
		}
		if (entries.size() >= _d->rows.size()) {
			break;
		}
		++hitCount;
		entries.push_back({
			.text = u"[%1] %2"_q.arg(
				hit.source == SearchSource::Semantic ? u"AI"_q : u"text"_q,
				hit.textPlain.simplified().left(120)),
			.action = [this, hit] {
				if (hasHost(hit.accountId)) {
					closeBox();
					host(hit.accountId).openMessage(hit.peerId, hit.msgId);
				}
			},
		});
	}

	if (_query.isEmpty()) {
		_d->hint = u"Quick actions (type to search messages or = for math)"_q;
	} else if (_query.startsWith(QLatin1Char('='))) {
		const auto expr = _query.mid(1).trimmed();
		if (expr.isEmpty()) {
			_d->hint = u"Type a math expression after ="_q;
		} else {
			const auto mathRes = PowerTools::evaluateMathExpression(expr);
			_d->hint = mathRes.ok
				? u"Math evaluation"_q
				: (mathRes.error.isEmpty()
					? u"Invalid math expression"_q
					: mathRes.error);
		}
	} else if (!error.isEmpty() && quickCount == 0) {
		_d->hint = error;
	} else {
		_d->hint = u"%1 local result(s)."_q.arg(quickCount + hitCount);
	}

	for (auto i = 0; i < static_cast<int>(_d->rows.size()); ++i) {
		auto &row = _d->rows[static_cast<std::size_t>(i)];
		if (i < static_cast<int>(entries.size())) {
			row->text = std::move(entries[static_cast<std::size_t>(i)].text);
			row->action = std::move(entries[static_cast<std::size_t>(i)].action);
			row->wrap->toggle(true, anim::type::instant);
		} else {
			row->action = {};
			row->wrap->toggle(false, anim::type::instant);
		}
	}
}
#else
CommandPaletteBox::CommandPaletteBox(QWidget *parent, AccountId accountId)
: QDialog(parent)
, _accountId(accountId ? accountId : host().activeAccountId()) {
	setWindowTitle(QStringLiteral("Spark Command Palette"));
	const auto layout = new QVBoxLayout(this);
	_input = new QLineEdit(this);
	_input->setPlaceholderText(
		QStringLiteral("Search captured messages of this account"));
	_results = new QListWidget(this);
	_hint = new QLabel(this);
	layout->addWidget(_input);
	layout->addWidget(_results);
	layout->addWidget(_hint);
	const auto summary = new QPushButton(
		QStringLiteral("Summarize Chat / Unread"),
		this);
	layout->addWidget(summary);
	connect(summary, &QPushButton::clicked, this, [this] { digest(); });
	_debounce = new QTimer(this);
	_debounce->setSingleShot(true);
	_debounce->setInterval(kDebounceMs);
	connect(_input, &QLineEdit::textChanged, this, [this] {
		Ai::Engine::cancel(_searchRequest);
		_debounce->start();
	});
	connect(_debounce, &QTimer::timeout, this, [this] {
		search(_input->text());
	});
	connect(
		_results,
		&QListWidget::itemActivated,
		this,
		[this](QListWidgetItem *) {
			const auto i = _results->currentRow();
			if (i >= 0 && i < _hits.size()) {
				const auto &hit = _hits[i];
				host(hit.accountId).openMessage(hit.peerId, hit.msgId);
			}
		});
}

void CommandPaletteBox::Show(QWidget *parent) {
	Show(parent, host().activeAccountId());
}

void CommandPaletteBox::Show(QWidget *parent, AccountId accountId) {
	if (SparkSettings::streamerMode()) {
		return;
	}
	const auto box = new CommandPaletteBox(parent, accountId);
	box->setAttribute(Qt::WA_DeleteOnClose);
	box->setProperty("sparkSensitiveOverlay", true);
	box->show();
}

void CommandPaletteBox::applyHits(
		const QVector<SearchHit> &hits,
		const QString &error) {
	_hits = hits;
	_results->clear();
	for (const auto &hit : hits) {
		if (hit.accountId == _accountId) {
			_results->addItem(hit.textPlain.simplified().left(160));
		}
	}
	_hint->setText(error.isEmpty()
		? QStringLiteral("%1 local results").arg(hits.size())
		: error);
}
#endif

void ShowLocalTranscription(
		QWidget *parent,
		AccountId accountId,
		const QString &mediaPath) {
	if (!accountId || mediaPath.isEmpty() || SparkSettings::streamerMode()) {
		return;
	}
#if defined(SPARK_DESKTOP_BUILD)
	ShowSparkStreamingBox(
		ResolveSessionController(parent),
		parent,
		u"Voice Transcription"_q,
		u"Transcribing locally with Whisper..."_q,
		[=](Ai::TextDone done, Ai::TokenDone) {
			return Ai::Engine::instance().requestTranscription(
				accountId,
				mediaPath,
				std::move(done));
		});
#else
	if (!parent) {
		return;
	}
	const auto box = new QDialog(parent);
	box->setAttribute(Qt::WA_DeleteOnClose);
	box->setProperty("sparkSensitiveOverlay", true);
	box->setWindowTitle(QStringLiteral("Spark local Whisper transcription"));
	const auto layout = new QVBoxLayout(box);
	const auto output = new QTextBrowser(box);
	output->setPlainText(QStringLiteral("Transcribing locally…"));
	output->setOpenExternalLinks(false);
	layout->addWidget(output);
	const auto cancel = new QPushButton(QStringLiteral("Cancel / Close"), box);
	layout->addWidget(cancel);
	QObject::connect(cancel, &QPushButton::clicked, box, &QDialog::close);
	const auto guard = QPointer<QDialog>(box);
	const auto request = Ai::Engine::instance().requestTranscription(
		accountId,
		mediaPath,
		[guard, output, accountId](QString text, QString error) {
			if (guard && hasHost(accountId) && !SparkSettings::streamerMode()) {
				output->setPlainText(error.isEmpty() ? text : error);
			}
		});
	QObject::connect(box, &QObject::destroyed, [request] {
		Ai::Engine::cancel(request);
	});
	box->show();
#endif
}

#if defined(SPARK_DESKTOP_BUILD)

void ShowSparkComposerAiMenu(
		not_null<Window::SessionController*> controller,
		QWidget *anchor,
		Fn<QString()> readDraft,
		Fn<void(QString)> applyDraft,
		PeerId peerId,
		TopicRootId topicRootId) {
	if (SparkSettings::streamerMode()) {
		return;
	}
	const auto accountId = static_cast<AccountId>(
		controller->session().userId().bare);
	const auto controllerWeak = base::make_weak(controller.get());
	const auto draft = readDraft ? readDraft() : QString();
	const auto hasDraft = !draft.trimmed().isEmpty();

	const auto menuParent = anchor
		? anchor->window()
		: static_cast<QWidget*>(controller->widget().get());
	const auto menu = new ::Ui::PopupMenu(menuParent, st::popupMenuWithIcons);
	menu->deleteOnHide(true);

	const auto applyWithToast = [=](QString updated) {
		if (applyDraft) {
			applyDraft(std::move(updated));
		}
		if (const auto strong = controllerWeak.get()) {
			strong->showToast(u"Draft updated."_q);
		}
	};

	if (hasDraft) {
		menu->addAction(
			u"Fix Grammar && Clarity"_q,
			[=] {
				const auto strong = controllerWeak.get();
				if (!strong) {
					return;
				}
				const auto latest = readDraft ? readDraft() : draft;
				if (latest.trimmed().isEmpty()) {
					return;
				}
				ShowSparkStreamingBox(
					strong,
					menuParent,
					u"Fix Grammar & Clarity"_q,
					u"Polishing draft locally..."_q,
					[=](Ai::TextDone done, Ai::TokenDone token) {
						return Ai::Engine::instance().requestRewrite(
							accountId,
							latest,
							u"clear, natural, and grammatically correct"_q,
							std::move(done),
							std::move(token));
					},
					u"Replace Draft"_q,
					applyWithToast);
			},
			&st::menuIconEdit);

		auto toneMenu = std::make_unique<::Ui::PopupMenu>(
			menu,
			st::popupMenuWithIcons);
		struct ToneOption {
			const char *label;
			const char *promptTone;
		};
		constexpr ToneOption kTones[] = {
			{ "Friendly", "warm and friendly" },
			{ "Professional", "clear and professional" },
			{ "Concise", "short and concise" },
			{ "Formal", "polite and formal" },
		};
		for (const auto &tone : kTones) {
			const auto toneLabel = QString::fromUtf8(tone.label);
			const auto toneInstruction = QString::fromUtf8(tone.promptTone);
			toneMenu->addAction(toneLabel, [=] {
				const auto strong = controllerWeak.get();
				if (!strong) {
					return;
				}
				const auto latest = readDraft ? readDraft() : draft;
				if (latest.trimmed().isEmpty()) {
					return;
				}
				ShowSparkStreamingBox(
					strong,
					menuParent,
					u"Change Tone: %1"_q.arg(toneLabel),
					u"Rewriting draft in %1 tone..."_q.arg(toneLabel.toLower()),
					[=](Ai::TextDone done, Ai::TokenDone token) {
						return Ai::Engine::instance().requestRewrite(
							accountId,
							latest,
							toneInstruction,
							std::move(done),
							std::move(token));
					},
					u"Replace Draft"_q,
					applyWithToast);
			});
		}
		menu->addAction(
			u"Change Tone"_q,
			std::move(toneMenu),
			&st::menuIconCustomize);

		const auto defaultLang = EffectiveTargetLanguage();
		menu->addAction(
			u"Translate Draft to %1"_q.arg(defaultLang),
			[=] {
				const auto strong = controllerWeak.get();
				if (!strong) {
					return;
				}
				const auto latest = readDraft ? readDraft() : draft;
				if (latest.trimmed().isEmpty()) {
					return;
				}
				ShowSparkStreamingBox(
					strong,
					menuParent,
					u"Translate Draft to %1"_q.arg(defaultLang),
					u"Translating draft to %1..."_q.arg(defaultLang),
					[=](Ai::TextDone done, Ai::TokenDone token) {
						return Ai::Engine::instance().requestTranslation(
							accountId,
							latest,
							defaultLang,
							std::move(done),
							std::move(token));
					},
					u"Replace Draft"_q,
					applyWithToast);
			},
			&st::menuIconTranslate);

		auto translateMenu = std::make_unique<::Ui::PopupMenu>(
			menu,
			st::popupMenuWithIcons);
		for (const auto *langRaw : kAiLanguages) {
			const auto lang = QString::fromUtf8(langRaw);
			translateMenu->addAction(lang, [=] {
				const auto strong = controllerWeak.get();
				if (!strong) {
					return;
				}
				const auto latest = readDraft ? readDraft() : draft;
				if (latest.trimmed().isEmpty()) {
					return;
				}
				ShowSparkStreamingBox(
					strong,
					menuParent,
					u"Translate Draft to %1"_q.arg(lang),
					u"Translating draft to %1..."_q.arg(lang),
					[=](Ai::TextDone done, Ai::TokenDone token) {
						return Ai::Engine::instance().requestTranslation(
							accountId,
							latest,
							lang,
							std::move(done),
							std::move(token));
					},
					u"Replace Draft"_q,
					applyWithToast);
			});
		}
		menu->addAction(
			u"Translate Draft..."_q,
			std::move(translateMenu),
			&st::menuIconTranslate);

		menu->addSeparator();
	}

	menu->addAction(
		u"Summarize Chat / Unread"_q,
		[=] {
			const auto strong = controllerWeak.get();
			if (!strong || !hasHost(accountId)) {
				return;
			}
			const auto effectivePeer = peerId
				? peerId
				: host(accountId).activePeerId();
			const auto effectiveTopic = peerId
				? topicRootId
				: host(accountId).activeTopicRootId();
			if (!effectivePeer) {
				strong->showToast(u"Open a chat first to summarize."_q);
				return;
			}
			const auto snapshots = host(accountId).unreadSnapshots(
				effectivePeer,
				effectiveTopic,
				kDigestLimit);
			if (snapshots.isEmpty()) {
				strong->showToast(u"No messages in this chat to summarize yet."_q);
				return;
			}
			ShowSparkStreamingBox(
				strong,
				menuParent,
				u"Chat Summary"_q,
				u"Summarizing chat messages locally..."_q,
				[=](Ai::TextDone done, Ai::TokenDone token) {
					return Ai::Engine::instance().requestDigest(
						accountId,
						snapshots,
						kDigestLimit,
						std::move(done),
						std::move(token));
				});
		},
		&st::menuIconArticle);

	menu->addAction(
		u"Ask Spark AI..."_q,
		[=] {
			if (const auto strong = controllerWeak.get()) {
				ShowAskSparkAiBox(strong, readDraft, applyDraft);
			}
		},
		&st::menuIconBot);

	menu->addSeparator();

	menu->addAction(
		u"Spark AI Settings..."_q,
		[=] {
			if (const auto strong = controllerWeak.get()) {
				strong->showSettings(SparkSettingsId());
			}
		},
		&st::menuIconSettings);

	auto popupPos = QCursor::pos();
	if (anchor) {
		menu->setForcedVerticalOrigin(::Ui::PopupMenu::VerticalOrigin::Bottom);
		popupPos = anchor->mapToGlobal(QPoint(anchor->width() / 2, 0));
	}
	menu->popup(::Ui::PopupMenu::ConstrainToParentScreen(menu, popupPos));
}

void ShowSparkItemTranscription(
		not_null<Window::SessionController*> controller,
		FullMsgId itemId) {
	if (SparkSettings::streamerMode()) {
		return;
	}
	const auto item = controller->session().data().message(itemId);
	const auto mediaWrapper = item ? item->media() : nullptr;
	const auto document = mediaWrapper ? mediaWrapper->document() : nullptr;
	if (!item || !document) {
		controller->showToast(u"Voice or video message is unavailable."_q);
		return;
	}

	const auto accountId = static_cast<AccountId>(
		controller->session().userId().bare);
	const auto sessionWeak = base::make_weak(&controller->session());
	const auto isRoundVideo = document->isVideoMessage();
	const auto extHint = DocumentExtensionHint(document);

	controller->show(Box([=](not_null<::Ui::GenericBox*> box) {
		struct TranscriptionState {
			std::shared_ptr<Data::DocumentMedia> mediaView;
			Ai::RequestHandle request;
			rpl::lifetime downloadLifetime;
			QString transcript;
			bool started = false;
			~TranscriptionState() {
				Ai::Engine::cancel(request);
			}
		};
		const auto state = box->lifetime().make_state<TranscriptionState>();

		box->setTitle(rpl::single(isRoundVideo
			? u"Video Message Transcription"_q
			: u"Voice Transcription"_q));
		box->setWidth(st::boxWideWidth);
		box->showLoading(true);

		const auto output = box->addRow(
			object_ptr<::Ui::FlatLabel>(
				box,
				isRoundVideo
					? u"Preparing video message..."_q
					: u"Preparing voice message..."_q,
				st::boxLabel));
		output->setSelectable(true);
		output->setDoubleClickSelectsParagraph(true);

		box->addLeftButton(rpl::single(u"Copy"_q), [=] {
			if (state->transcript.trimmed().isEmpty()) {
				box->showToast(u"Transcript is not ready yet."_q);
				return;
			}
			QGuiApplication::clipboard()->setText(state->transcript);
			box->showToast(u"Transcript copied to clipboard."_q);
		});

		box->addButton(rpl::single(u"Close"_q), [=] {
			box->closeBox();
		});

		const auto handleDone = [=](QString text, QString error) {
			crl::on_main(box, [=] {
				box->showLoading(false);
				if (!error.isEmpty()) {
					output->setText(error);
					return;
				}
				state->transcript = text.trimmed();
				output->setText(state->transcript.isEmpty()
					? u"(No speech detected.)"_q
					: state->transcript);
			});
		};

		const auto startFromPath = [=](const QString &path) {
			if (state->started) {
				return;
			}
			state->started = true;
			state->downloadLifetime.destroy();
			output->setText(u"Transcribing locally with Whisper..."_q);
			state->request = Ai::Engine::instance().requestTranscription(
				accountId,
				path,
				handleDone);
		};

		const auto startFromBytes = [=](QByteArray bytes) {
			if (state->started) {
				return;
			}
			state->started = true;
			state->downloadLifetime.destroy();
			output->setText(u"Transcribing locally with Whisper..."_q);
			state->request = Ai::Engine::instance().requestTranscriptionBytes(
				accountId,
				std::move(bytes),
				extHint,
				handleDone);
		};

		const auto diskPath = document->filepath(true);
		if (!diskPath.isEmpty() && QFileInfo::exists(diskPath)) {
			startFromPath(diskPath);
			return;
		}

		state->mediaView = document->createMediaView();
		state->mediaView->automaticLoad(itemId, item);
		if (!state->mediaView->bytes().isEmpty()) {
			startFromBytes(state->mediaView->bytes());
			return;
		}

		if (!document->loading()) {
			document->save(itemId, QString(), LoadFromCloudOrLocal, false);
		}
		if (!state->mediaView->bytes().isEmpty()) {
			startFromBytes(state->mediaView->bytes());
			return;
		}
		const auto postSavePath = document->filepath(true);
		if (!postSavePath.isEmpty() && QFileInfo::exists(postSavePath)) {
			startFromPath(postSavePath);
			return;
		}

		output->setText(isRoundVideo
			? u"Downloading video message..."_q
			: u"Downloading voice message..."_q);

		if (const auto session = sessionWeak.get()) {
			session->downloaderTaskFinished(
			) | rpl::on_next([=] {
				if (state->started || !sessionWeak) {
					return;
				}
				if (state->mediaView && !state->mediaView->bytes().isEmpty()) {
					startFromBytes(state->mediaView->bytes());
					return;
				}
				const auto readyPath = document->filepath(true);
				if (!readyPath.isEmpty() && QFileInfo::exists(readyPath)) {
					startFromPath(readyPath);
				}
			}, state->downloadLifetime);
		}
	}), ::Ui::LayerOption::KeepOther);
}

void ShowSparkMessageAiAction(
		not_null<Window::SessionController*> controller,
		const QString &text,
		const QString &actionKind,
		const QString &targetLanguage) {
	const auto trimmed = text.trimmed();
	if (SparkSettings::streamerMode() || trimmed.isEmpty()) {
		return;
	}
	const auto accountId = static_cast<AccountId>(
		controller->session().userId().bare);
	const auto kind = actionKind.trimmed().toLower();

	if (kind == u"translate"_q) {
		const auto lang = !targetLanguage.trimmed().isEmpty()
			? targetLanguage.trimmed()
			: EffectiveTargetLanguage();
		ShowSparkStreamingBox(
			controller,
			controller->widget().get(),
			u"Translate to %1"_q.arg(lang),
			u"Translating locally to %1..."_q.arg(lang),
			[=](Ai::TextDone done, Ai::TokenDone token) {
				return Ai::Engine::instance().requestTranslation(
					accountId,
					trimmed,
					lang,
					std::move(done),
					std::move(token));
			});
	} else if (kind == u"summarize"_q) {
		ShowSparkStreamingBox(
			controller,
			controller->widget().get(),
			u"Message Summary"_q,
			u"Summarizing message locally..."_q,
			[=](Ai::TextDone done, Ai::TokenDone token) {
				return Ai::Engine::instance().requestPrompt(
					accountId,
					u"Summarize the following message concisely into its key points. Keep the same language as the message unless requested otherwise. Output ONLY the summary."_q,
					trimmed,
					std::move(done),
					std::move(token));
			});
	} else if (kind == u"explain"_q) {
		ShowSparkStreamingBox(
			controller,
			controller->widget().get(),
			u"Explain Message"_q,
			u"Analyzing message locally..."_q,
			[=](Ai::TextDone done, Ai::TokenDone token) {
				return Ai::Engine::instance().requestPrompt(
					accountId,
					u"Explain the meaning, context, and any technical, cultural, or idiomatic references in the following message clearly and concisely."_q,
					trimmed,
					std::move(done),
					std::move(token));
			});
	}
}

void ShowSparkMessageMetadataBox(
		not_null<Window::SessionController*> controller,
		FullMsgId itemId) {
	if (SparkSettings::streamerMode()) {
		return;
	}
	const auto item = controller->session().data().message(itemId);
	if (!item) {
		controller->showToast(u"Message is unavailable."_q);
		return;
	}

	struct MetadataRow {
		QString label;
		QString displayValue;
		QString copyValue;
	};
	std::vector<MetadataRow> rows;
	QJsonObject json;

	const auto pushRow = [&](
			const QString &label,
			const QString &displayValue,
			const QString &copyValue = {}) {
		if (displayValue.isEmpty()) {
			return;
		}
		rows.push_back({
			.label = label,
			.displayValue = displayValue,
			.copyValue = copyValue.isEmpty() ? displayValue : copyValue,
		});
	};

	const auto msgBare = item->id.bare;
	json.insert(u"message_id"_q, static_cast<qint64>(msgBare));
	json.insert(u"is_server_id"_q, IsServerMsgId(item->id));
	pushRow(
		u"Message ID"_q,
		IsServerMsgId(item->id)
			? QString::number(msgBare)
			: u"%1 (local)"_q.arg(msgBare),
		QString::number(msgBare));

	const auto peer = item->history()->peer;
	auto barePeerId = uint64(0);
	auto botApiPeerId = QString();
	auto peerKind = QString();
	if (peerIsUser(peer->id)) {
		barePeerId = peerToUser(peer->id).bare;
		botApiPeerId = QString::number(barePeerId);
		peerKind = peer->isSelf()
			? u"Saved Messages"_q
			: (peer->asUser() && peer->asUser()->isBot())
			? u"Bot"_q
			: u"User"_q;
	} else if (peerIsChat(peer->id)) {
		barePeerId = peerToChat(peer->id).bare;
		botApiPeerId = u"-%1"_q.arg(barePeerId);
		peerKind = u"Basic Group"_q;
	} else if (peerIsChannel(peer->id)) {
		barePeerId = peerToChannel(peer->id).bare;
		botApiPeerId = u"-100%1"_q.arg(barePeerId);
		peerKind = peer->isMegagroup() ? u"Supergroup"_q : u"Channel"_q;
	}
	json.insert(u"peer_id_bare"_q, QString::number(barePeerId));
	json.insert(u"peer_id_bot_api"_q, botApiPeerId);
	json.insert(u"peer_type"_q, peerKind);
	pushRow(
		u"Peer ID"_q,
		u"%1 · Bot API: %2 (%3)"_q.arg(barePeerId).arg(botApiPeerId, peerKind),
		botApiPeerId);

	const auto sender = item->from();
	auto bareSenderId = uint64(0);
	if (peerIsUser(sender->id)) {
		bareSenderId = peerToUser(sender->id).bare;
	} else if (peerIsChat(sender->id)) {
		bareSenderId = peerToChat(sender->id).bare;
	} else if (peerIsChannel(sender->id)) {
		bareSenderId = peerToChannel(sender->id).bare;
	}
	json.insert(u"sender_id"_q, QString::number(bareSenderId));
	json.insert(u"sender_name"_q, sender->name());
	pushRow(
		u"Sender ID"_q,
		u"%1 (%2)"_q.arg(bareSenderId).arg(sender->name()),
		QString::number(bareSenderId));

	auto dcId = int32(0);
	if (const auto media = item->media()) {
		if (const auto document = media->document()) {
			dcId = document->videoPreloadLocation().dcId();
			if (!dcId) {
				dcId = ExtractDownloadLocationDc(
					document->thumbnailLocation().file());
			}
		} else if (const auto photo = media->photo()) {
			dcId = ExtractDownloadLocationDc(
				photo->location(Data::PhotoSize::Large).file());
			if (!dcId) {
				dcId = ExtractDownloadLocationDc(
					photo->location(Data::PhotoSize::Thumbnail).file());
			}
		}
	}
	if (!dcId) {
		dcId = ExtractDownloadLocationDc(sender->userpicLocation().file());
	}
	if (!dcId) {
		dcId = ExtractDownloadLocationDc(peer->userpicLocation().file());
	}
	if (dcId > 0) {
		json.insert(u"dc_id"_q, dcId);
	}
	pushRow(
		u"Datacenter"_q,
		FormatDcWithRegion(dcId),
		(dcId > 0) ? QString::number(dcId) : u"Unknown"_q);

	const auto sentDate = item->date();
	if (sentDate > 0) {
		json.insert(u"date_unix"_q, static_cast<qint64>(sentDate));
		pushRow(
			u"Sent Date"_q,
			FormatTimestampValue(sentDate),
			QString::number(sentDate));
	}
	if (const auto edited = item->Get<HistoryMessageEdited>()
		; edited && edited->date > 0) {
		json.insert(u"edit_date_unix"_q, static_cast<qint64>(edited->date));
		pushRow(
			u"Edited Date"_q,
			FormatTimestampValue(edited->date),
			QString::number(edited->date));
	}
	if (item->isSparkDeleted()) {
		const auto deletedAt = static_cast<TimeId>(item->sparkDeletedAt());
		json.insert(u"spark_deleted"_q, true);
		json.insert(u"deleted_date_unix"_q, static_cast<qint64>(deletedAt));
		pushRow(
			u"Deleted Date"_q,
			deletedAt > 0
				? FormatTimestampValue(deletedAt)
				: u"Retained by Spark Anti-Delete"_q,
			deletedAt > 0 ? QString::number(deletedAt) : u"true"_q);
	}

	const auto viewsCount = item->viewsCount();
	if (viewsCount >= 0) {
		json.insert(u"views"_q, viewsCount);
		pushRow(
			u"Views"_q,
			QString::number(viewsCount),
			QString::number(viewsCount));
	}
	if (const auto viewsInfo = item->Get<HistoryMessageViews>()
		; viewsInfo && viewsInfo->forwardsCount > 0) {
		json.insert(u"forwards"_q, viewsInfo->forwardsCount);
		pushRow(
			u"Forwards"_q,
			QString::number(viewsInfo->forwardsCount),
			QString::number(viewsInfo->forwardsCount));
	}

	if (const auto replyTo = item->replyToId()) {
		json.insert(u"reply_to_msg_id"_q, static_cast<qint64>(replyTo.bare));
		pushRow(
			u"Reply-To ID"_q,
			QString::number(replyTo.bare),
			QString::number(replyTo.bare));
	}
	if (const auto topicRoot = item->topicRootId()) {
		json.insert(u"topic_root_id"_q, static_cast<qint64>(topicRoot.bare));
		pushRow(
			u"Topic Root ID"_q,
			QString::number(topicRoot.bare),
			QString::number(topicRoot.bare));
	}

	const auto &original = item->originalText();
	json.insert(u"text_length"_q, static_cast<int>(original.text.size()));
	std::map<QString, int> entityCounts;
	QJsonArray entitiesJson;
	for (const auto &entity : original.entities) {
		const auto typeName = EntityTypeName(entity.type());
		++entityCounts[typeName];
		QJsonObject entObj;
		entObj.insert(u"type"_q, typeName);
		entObj.insert(u"offset"_q, entity.offset());
		entObj.insert(u"length"_q, entity.length());
		entitiesJson.append(entObj);
	}
	json.insert(u"entities_count"_q, static_cast<int>(original.entities.size()));
	json.insert(u"entities"_q, entitiesJson);
	if (original.entities.empty()) {
		pushRow(
			u"Entities"_q,
			u"0 (Text length: %1)"_q.arg(original.text.size()),
			u"0"_q);
	} else {
		QStringList breakdown;
		for (const auto &[name, count] : entityCounts) {
			breakdown.push_back(u"%1 ×%2"_q.arg(name).arg(count));
		}
		const auto summary = u"%1 (%2)"_q
			.arg(original.entities.size())
			.arg(breakdown.join(u", "_q));
		pushRow(u"Entities"_q, summary, summary);
	}

	if (const auto media = item->media()) {
		QJsonObject mediaJson;
		if (const auto document = media->document()) {
			const auto docIdStr = QString::number(document->id);
			mediaJson.insert(u"kind"_q, u"document"_q);
			mediaJson.insert(u"id"_q, docIdStr);
			mediaJson.insert(u"mime_type"_q, document->mimeString());
			mediaJson.insert(u"filename"_q, document->filename());
			mediaJson.insert(u"size_bytes"_q, static_cast<qint64>(document->size));
			pushRow(u"Document ID"_q, docIdStr, docIdStr);
			if (!document->mimeString().isEmpty()) {
				pushRow(
					u"MIME Type"_q,
					document->mimeString(),
					document->mimeString());
			}
			if (!document->filename().isEmpty()) {
				pushRow(
					u"File Name"_q,
					document->filename(),
					document->filename());
			}
			if (document->size > 0) {
				pushRow(
					u"File Size"_q,
					u"%1 (%2 bytes)"_q
						.arg(::Ui::FormatSizeText(document->size))
						.arg(document->size),
					QString::number(document->size));
			}
			if (!document->dimensions.isEmpty()) {
				const auto dims = u"%1×%2"_q
					.arg(document->dimensions.width())
					.arg(document->dimensions.height());
				mediaJson.insert(u"width"_q, document->dimensions.width());
				mediaJson.insert(u"height"_q, document->dimensions.height());
				pushRow(u"Dimensions"_q, dims, dims);
			}
		} else if (const auto photo = media->photo()) {
			const auto photoIdStr = QString::number(photo->id);
			const auto dims = u"%1×%2"_q.arg(photo->width()).arg(photo->height());
			const auto bytes = photo->imageByteSize(Data::PhotoSize::Large);
			mediaJson.insert(u"kind"_q, u"photo"_q);
			mediaJson.insert(u"id"_q, photoIdStr);
			mediaJson.insert(u"width"_q, photo->width());
			mediaJson.insert(u"height"_q, photo->height());
			pushRow(u"Photo ID"_q, photoIdStr, photoIdStr);
			pushRow(u"Dimensions"_q, dims, dims);
			if (bytes > 0) {
				mediaJson.insert(u"size_bytes"_q, bytes);
				pushRow(
					u"Photo Size"_q,
					u"%1 (%2 bytes)"_q
						.arg(::Ui::FormatSizeText(bytes))
						.arg(bytes),
					QString::number(bytes));
			}
		}
		if (!mediaJson.isEmpty()) {
			json.insert(u"media"_q, mediaJson);
		}
	}

	const auto formattedJson = QString::fromUtf8(
		QJsonDocument(json).toJson(QJsonDocument::Indented));

	controller->show(Box([=](not_null<::Ui::GenericBox*> box) {
		box->setTitle(rpl::single(u"Message Details"_q));
		box->setWidth(st::boxWideWidth);

		const auto container = box->verticalLayout();
		::Ui::AddSubsectionTitle(
			container,
			rpl::single(u"Click any row to copy"_q));

		for (const auto &row : rows) {
			const auto button = container->add(object_ptr<::Ui::SettingsButton>(
				container,
				rpl::single(u"%1: %2"_q.arg(row.label, row.displayValue)),
				st::defaultSettingsButton));
			button->setClickedCallback([=, label = row.label, value = row.copyValue] {
				QGuiApplication::clipboard()->setText(value);
				box->showToast(u"%1 copied to clipboard."_q.arg(label));
			});
		}

		box->addLeftButton(rpl::single(u"Copy JSON"_q), [=] {
			QGuiApplication::clipboard()->setText(formattedJson);
			box->showToast(u"Message JSON copied to clipboard."_q);
		});

		box->addButton(rpl::single(u"Close"_q), [=] {
			box->closeBox();
		});
	}), ::Ui::LayerOption::KeepOther);
}

void RepeatSparkMessage(
		not_null<Window::SessionController*> controller,
		FullMsgId itemId) {
	const auto item = controller->session().data().message(itemId);
	if (!item
		|| !item->isRegular()
		|| item->isService()
		|| item->isSending()
		|| item->hasFailed()) {
		return;
	}

	const auto history = item->history();
	const auto peer = history->peer;
	const auto thread = item->topic()
		? static_cast<Data::Thread*>(item->topic())
		: item->savedSublist()
		? static_cast<Data::Thread*>(item->savedSublist())
		: static_cast<Data::Thread*>(history.get());

	if (!Data::CanSend(thread, item->requiredSendRight())) {
		controller->showToast(u"You cannot send this message in this chat."_q);
		return;
	}
	if (peer->slowmodeSecondsLeft() > 0) {
		controller->showToast(u"Slow mode is active in this chat."_q);
		return;
	}

	auto action = Api::SendAction(thread);
	action.clearDraft = false;
	if (const auto sublistPeer = item->sublistPeerId()) {
		action.replyTo.monoforumPeerId = sublistPeer;
	}
	if (const auto replyTo = item->replyToId()) {
		action.replyTo.messageId = FullMsgId(peer->id, replyTo);
		if (item->topic()) {
			action.replyTo.topicRootId = item->topicRootId();
		}
	}

	auto message = Api::MessageToSend(action);
	const auto &original = item->originalText();
	message.textWithTags = {
		original.text,
		TextUtilities::ConvertEntitiesToTextTags(original.entities),
	};

	if (const auto media = item->media()) {
		if (const auto document = media->document(); document && !document->isNull()) {
			Api::SendExistingDocument(std::move(message), document);
			return;
		}
		if (const auto photo = media->photo(); photo && !photo->isNull()) {
			Api::SendExistingPhoto(std::move(message), photo);
			return;
		}
		if (!media->webpage() && message.textWithTags.text.trimmed().isEmpty()) {
			controller->showToast(u"This media type cannot be repeated directly."_q);
			return;
		}
	}

	if (message.textWithTags.text.trimmed().isEmpty()) {
		return;
	}
	controller->session().api().sendMessage(std::move(message));
}

void AddSparkMessageContextActions(
		not_null<::Ui::PopupMenu*> menu,
		not_null<Window::SessionController*> controller,
		not_null<HistoryItem*> item) {
	if (SparkSettings::streamerMode()) {
		return;
	}

	const auto accountId = static_cast<AccountId>(
		controller->session().userId().bare);
	const auto peerId = static_cast<PeerId>(item->history()->peer->id.value);
	const auto msgId = static_cast<MsgId>(item->id.bare);
	const auto itemId = item->fullId();
	const auto controllerWeak = base::make_weak(controller.get());

	if (!menu->empty()) {
		menu->addSeparator();
	}

	const auto media = item->media();
	const auto document = media ? media->document() : nullptr;
	if (document
		&& (document->isVoiceMessage() || document->isVideoMessage())
		&& SparkSettings::voiceTranscriptionEnabled()) {
		menu->addAction(
			u"Transcribe Voice"_q,
			[=] {
				if (const auto strong = controllerWeak.get()) {
					ShowSparkItemTranscription(strong, itemId);
				}
			},
			&st::menuIconSoundOn);
	}

	const auto messageText = ExtractMessageOrGroupText(item);
	if (!messageText.isEmpty()) {
		auto aiMenu = std::make_unique<::Ui::PopupMenu>(
			menu,
			st::popupMenuWithIcons);
		const auto defaultLang = EffectiveTargetLanguage();

		aiMenu->addAction(
			u"Translate (%1)"_q.arg(defaultLang),
			[=] {
				if (const auto strong = controllerWeak.get()) {
					ShowSparkMessageAiAction(
						strong,
						messageText,
						u"translate"_q,
						defaultLang);
				}
			},
			&st::menuIconTranslate);

		auto translateToMenu = std::make_unique<::Ui::PopupMenu>(
			aiMenu.get(),
			st::popupMenuWithIcons);
		for (const auto *langRaw : kAiLanguages) {
			const auto lang = QString::fromUtf8(langRaw);
			translateToMenu->addAction(lang, [=] {
				if (const auto strong = controllerWeak.get()) {
					ShowSparkMessageAiAction(
						strong,
						messageText,
						u"translate"_q,
						lang);
				}
			});
		}
		aiMenu->addAction(
			u"Translate to..."_q,
			std::move(translateToMenu),
			&st::menuIconTranslate);

		aiMenu->addAction(
			u"Summarize"_q,
			[=] {
				if (const auto strong = controllerWeak.get()) {
					ShowSparkMessageAiAction(
						strong,
						messageText,
						u"summarize"_q);
				}
			},
			&st::menuIconArticle);

		aiMenu->addAction(
			u"Explain"_q,
			[=] {
				if (const auto strong = controllerWeak.get()) {
					ShowSparkMessageAiAction(
						strong,
						messageText,
						u"explain"_q);
				}
			},
			&st::menuIconFaq);

		menu->addAction(
			u"Spark AI"_q,
			std::move(aiMenu),
			&st::menuIconBot);
	}

	const auto thread = item->topic()
		? static_cast<Data::Thread*>(item->topic())
		: item->savedSublist()
		? static_cast<Data::Thread*>(item->savedSublist())
		: static_cast<Data::Thread*>(item->history().get());
	const auto canRepeatContent = [&] {
		if (!item->isRegular()
			|| item->isService()
			|| item->isSending()
			|| item->hasFailed()
			|| item->isScheduled()) {
			return false;
		}
		if (!Data::CanSend(thread, item->requiredSendRight())) {
			return false;
		}
		if (media) {
			if ((document && !document->isNull())
				|| (media->photo() && !media->photo()->isNull())) {
				return true;
			}
			if (!media->webpage()) {
				return !item->originalText().text.trimmed().isEmpty();
			}
		}
		return !item->originalText().text.trimmed().isEmpty();
	}();

	if (canRepeatContent) {
		menu->addAction(
			u"Repeat (+1)"_q,
			[=] {
				if (const auto strong = controllerWeak.get()) {
					RepeatSparkMessage(strong, itemId);
				}
			},
			&st::menuIconSend);
	}

	menu->addAction(
		u"Edit && Delete History"_q,
		[=] {
			if (const auto strong = controllerWeak.get()) {
				RevisionsBox::Show(
					strong->widget().get(),
					accountId,
					peerId,
					msgId);
			}
		},
		&st::menuIconRestore);

	menu->addAction(
		u"Message Details"_q,
		[=] {
			if (const auto strong = controllerWeak.get()) {
				ShowSparkMessageMetadataBox(strong, itemId);
			}
		},
		&st::menuIconInfo);

	QJsonObject pluginContext;
	pluginContext.insert(u"account_id"_q, QString::number(accountId));
	pluginContext.insert(u"peer_id"_q, QString::number(peerId));
	pluginContext.insert(u"msg_id"_q, QString::number(msgId));
	for (const auto &action
		: Plugins::PythonEngine::instance().cachedMenuItems(accountId)) {
		if (action.menuType == u"MESSAGE_CONTEXT_MENU"_q) {
			menu->addAction(
				action.text,
				crl::guard(controller, [action, pluginContext] {
					Plugins::PythonEngine::instance().requestMenu(
						action,
						pluginContext);
				}),
				&st::menuIconExperimental);
		}
	}
}

#endif

} // namespace Spark::Ui
