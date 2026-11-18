// Spark Desktop - Module A.3: revision history box + LCS-based diff.
#include "spark/ui/revisions_box.h"

#include "spark/spark_host.h"
#include "spark/spark_i18n.h"
#include "spark/spark_settings.h"
#include "spark/storage/spark_database.h"

#include <QtCore/QDateTime>
#include <QtCore/QLocale>
#include <QtCore/QPointer>
#include <QtCore/QStringList>
#include <QtCore/QTimeZone>

#include <algorithm>
#include <cstddef>
#include <optional>
#include <utility>
#include <vector>

#if defined(SPARK_DESKTOP_BUILD)
#  include "boxes/abstract_box.h"
#  include "styles/style_layers.h"
#  include "ui/text/text_utilities.h"
#  include "ui/vertical_list.h"
#  include "ui/widgets/labels.h"
#  include "ui/wrap/vertical_layout.h"

#  include <QtGui/QClipboard>
#  include <QtGui/QGuiApplication>
#  include <crl/crl_async.h>
#  include <crl/crl_on_main.h>
#  include <rpl/producer.h>
#else
#  include <QtWidgets/QTextBrowser>
#  include <QtWidgets/QVBoxLayout>
#endif

namespace Spark {
namespace Ui {
namespace {

constexpr int kMaxDiffLines = 2000;

[[nodiscard]] QString FormatLocalTime(TimeId seconds) {
	if (seconds <= 0) {
		return Spark::Tr("(unknown)", "(неизвестно)", "(unbekannt)");
	}
	const auto dt = QDateTime::fromSecsSinceEpoch(seconds).toLocalTime();
	return QLocale().toString(dt, QLocale::ShortFormat);
}

struct VersionEntry {
	TimeId date = 0;
	QString text;
	QString media;
	QString label;
};

#if !defined(SPARK_DESKTOP_BUILD)
[[nodiscard]] QString FormatIsoTime(TimeId seconds) {
	if (seconds <= 0) {
		return Spark::Tr("(unknown)", "(неизвестно)", "(unbekannt)");
	}
	return QDateTime::fromSecsSinceEpoch(seconds, QTimeZone::utc())
		.toString(Qt::ISODate);
}

[[nodiscard]] QString HtmlFromDiff(const QVector<DiffLine> &diff) {
	QString html = QStringLiteral(
		"<pre style='white-space:pre-wrap;font-family:monospace'>");
	for (const auto &line : diff) {
		const QString safe = line.text.toHtmlEscaped();
		if (line.kind == '+') {
			html += QStringLiteral(
				"<span style='color:#0a0'>+ %1</span><br>").arg(safe);
		} else if (line.kind == '-') {
			html += QStringLiteral(
				"<span style='color:#c00'>- %1</span><br>").arg(safe);
		} else {
			html += QStringLiteral(
				"<span style='color:#888'>  %1</span><br>").arg(safe);
		}
	}
	html += QStringLiteral("</pre>");
	return html;
}

[[nodiscard]] QString BuildHistoryHtml(
		AccountId accountId,
		PeerId peerId,
		MsgId msgId) {
	const AccountId resolvedAccount = accountId
		? accountId
		: host().activeAccountId();
	StorageQueue::instance().flush();
	const std::vector<EditedRevision> revisions =
		Storage::revisionsFor(resolvedAccount, peerId, msgId);
	const std::optional<DeletedRecord> deleted =
		Storage::deletedMessage(resolvedAccount, peerId, msgId);

	auto &adapter = accountId ? host(accountId) : host();
	QString currentText;
	QString currentMedia;
	if (const auto live = adapter.liveSnapshot(peerId, msgId)) {
		currentText = live->textPlain;
		currentMedia = live->mediaPath;
	} else if (deleted) {
		currentText = deleted->snapshot.textPlain;
		currentMedia = deleted->snapshot.mediaPath;
	} else if (!revisions.empty()) {
		currentText = revisions.back().oldText;
		currentMedia = revisions.back().oldMediaPath;
	}

	std::vector<VersionEntry> versions;
	versions.reserve(revisions.size() + 1);
	for (const auto &revision : revisions) {
		versions.push_back(VersionEntry{
			revision.editDate,
			revision.oldText,
			revision.oldMediaPath,
			Spark::Tr(
				"state before edit at %1",
				"версия до правки (%1)",
				"Zustand vor Bearbeitung am %1")
				.arg(FormatIsoTime(revision.editDate)),
		});
	}
	versions.push_back(VersionEntry{
		0,
		currentText,
		currentMedia,
		Spark::Tr("current text", "текущий текст", "aktueller Text"),
	});

	QString html = QStringLiteral("<html><body><h2>%1</h2>").arg(
		Spark::Tr(
			"Edit &amp; Delete History",
			"История изменений и удалений",
			"Bearbeitungs- &amp; Löschverlauf"));
	html += QStringLiteral("<p>%1</p>").arg(
		Spark::Tr(
			"peer %1 &middot; msg %2",
			"чат %1 &middot; сообщ. %2",
			"Peer %1 &middot; Nachr. %2")
			.arg(static_cast<qlonglong>(peerId))
			.arg(static_cast<qlonglong>(msgId)));

	if (revisions.empty()) {
		html += QStringLiteral("<p><i>%1</i></p>").arg(
			Spark::Tr(
				"No archived edits for this message.",
				"Для этого сообщения нет сохранённых изменений.",
				"Keine archivierten Bearbeitungen für diese Nachricht."));
	}

	for (std::size_t i = 0; i + 1 < versions.size(); ++i) {
		const VersionEntry &before = versions[i];
		const VersionEntry &after = versions[i + 1];
		const QVector<DiffLine> diff =
			ComputeLcsDiff(before.text, after.text);
		html += QStringLiteral("<h3>%1</h3>").arg(
			Spark::Tr(
				"Change %1: %2 &rarr; %3",
				"Изменение %1: %2 &rarr; %3",
				"Änderung %1: %2 &rarr; %3")
				.arg(static_cast<int>(i + 1))
				.arg(before.label, after.label));
		html += HtmlFromDiff(diff);
		if (!before.media.isEmpty()) {
			html += QStringLiteral("<p><i>%1</i></p>").arg(
				Spark::Tr(
					"old media path: %1",
					"прежний путь к медиа: %1",
					"alter Medienpfad: %1")
					.arg(before.media.toHtmlEscaped()));
		}
		html += QStringLiteral("<p><i>%1</i></p>").arg(
			Spark::Tr(
				"edit date: %1",
				"дата правки: %1",
				"Bearbeitungsdatum: %1")
				.arg(FormatIsoTime(before.date)));
	}

	html += QStringLiteral("<h3>%1</h3><pre "
		"style='white-space:pre-wrap'>%2</pre>")
		.arg(
			Spark::Tr("Current text", "Текущий текст", "Aktueller Text"),
			currentText.toHtmlEscaped());
	if (!currentMedia.isEmpty()) {
		html += QStringLiteral("<p><i>%1</i></p>").arg(
			Spark::Tr(
				"media path: %1",
				"путь к медиа: %1",
				"Medienpfad: %1")
				.arg(currentMedia.toHtmlEscaped()));
	}

	if (deleted) {
		html += QStringLiteral("<h3 style='color:#b00'>%1</h3>").arg(
			Spark::Tr(
				"Deleted at %1",
				"Удалено %1",
				"Gelöscht am %1")
				.arg(FormatIsoTime(deleted->deletedAt)));
		html += QStringLiteral("<p>%1</p>").arg(
			Spark::Tr(
				"TTL expired: %1<br>deleted text: %2<br>media path: %3",
				"Срок TTL истёк: %1<br>удалённый текст: %2<br>путь к медиа: %3",
				"TTL abgelaufen: %1<br>gelöschter Text: %2<br>Medienpfad: %3")
				.arg(deleted->isTtlExpired
						? Spark::Tr("yes", "да", "ja")
						: Spark::Tr("no", "нет", "nein"),
					deleted->snapshot.textPlain.toHtmlEscaped(),
					deleted->snapshot.mediaPath.toHtmlEscaped()));
	} else {
		html += QStringLiteral("<p><i>%1</i></p>").arg(
			Spark::Tr(
				"No archived deletion for this message.",
				"Для этого сообщения нет записи об удалении.",
				"Keine archivierte Löschung für diese Nachricht."));
	}
	html += QStringLiteral("</body></html>");
	return html;
}
#endif

} // namespace

QVector<DiffLine> ComputeLcsDiff(
		const QString &oldText,
		const QString &newText) {
	const QStringList a = oldText.split(QLatin1Char('\n'));
	const QStringList b = newText.split(QLatin1Char('\n'));
	const int n = a.size();
	const int m = b.size();
	QVector<DiffLine> out;

	// Bound the O(n*m) DP table on pathological inputs: emit a complete
	// remove-then-add script instead of eliding anything.
	if (n > kMaxDiffLines || m > kMaxDiffLines) {
		out.reserve(n + m);
		for (const QString &line : a) {
			out.push_back(DiffLine{ '-', line });
		}
		for (const QString &line : b) {
			out.push_back(DiffLine{ '+', line });
		}
		return out;
	}

	std::vector<std::vector<int>> dp(
		static_cast<std::size_t>(n) + 1,
		std::vector<int>(static_cast<std::size_t>(m) + 1, 0));
	for (int i = n - 1; i >= 0; --i) {
		for (int j = m - 1; j >= 0; --j) {
			if (a.at(i) == b.at(j)) {
				dp[static_cast<std::size_t>(i)][static_cast<std::size_t>(j)] =
					dp[static_cast<std::size_t>(i) + 1]
						[static_cast<std::size_t>(j) + 1] + 1;
			} else {
				dp[static_cast<std::size_t>(i)][static_cast<std::size_t>(j)] =
					(std::max)(
						dp[static_cast<std::size_t>(i) + 1]
							[static_cast<std::size_t>(j)],
						dp[static_cast<std::size_t>(i)]
							[static_cast<std::size_t>(j) + 1]);
			}
		}
	}

	out.reserve(n + m);
	int i = 0;
	int j = 0;
	while (i < n && j < m) {
		if (a.at(i) == b.at(j)) {
			out.push_back(DiffLine{ ' ', a.at(i) });
			++i;
			++j;
		} else if (dp[static_cast<std::size_t>(i) + 1]
				[static_cast<std::size_t>(j)]
			>= dp[static_cast<std::size_t>(i)]
				[static_cast<std::size_t>(j) + 1]) {
			out.push_back(DiffLine{ '-', a.at(i) });
			++i;
		} else {
			out.push_back(DiffLine{ '+', b.at(j) });
			++j;
		}
	}
	while (i < n) {
		out.push_back(DiffLine{ '-', a.at(i) });
		++i;
	}
	while (j < m) {
		out.push_back(DiffLine{ '+', b.at(j) });
		++j;
	}
	return out;
}

QString RenderUnifiedDiff(const QVector<DiffLine> &diff) {
	QString out;
	for (const auto &line : diff) {
		out += QLatin1Char(line.kind);
		out += line.text;
		out += QLatin1Char('\n');
	}
	return out;
}

#if defined(SPARK_DESKTOP_BUILD)
// ---------------------------------------------------------------------------
// Native Telegram Desktop BoxContent implementation.
// ---------------------------------------------------------------------------

RevisionsBox::~RevisionsBox() = default;

RevisionsBox::RevisionsBox(QWidget *parent, PeerId peerId, MsgId msgId)
: RevisionsBox(parent, host().activeAccountId(), peerId, msgId) {
}

RevisionsBox::RevisionsBox(
	QWidget *,
	AccountId accountId,
	PeerId peerId,
	MsgId msgId)
: _accountId(accountId ? accountId : host().activeAccountId())
, _peerId(peerId)
, _msgId(msgId) {
}

void RevisionsBox::Show(QWidget *parent, PeerId peerId, MsgId msgId) {
	Show(parent, host().activeAccountId(), peerId, msgId);
}

void RevisionsBox::Show(
		QWidget *,
		AccountId accountId,
		PeerId peerId,
		MsgId msgId) {
	::Ui::show(Box<RevisionsBox>(accountId, peerId, msgId));
}

void RevisionsBox::prepare() {
	constexpr auto kBoxWidth = 520;
	constexpr auto kBoxMaxHeight = 560;

	setTitle(Spark::TrValue(
		"Edit & Delete History",
		"История изменений и удалений",
		"Bearbeitungs- & Löschverlauf"));
	setDimensions(kBoxWidth, kBoxMaxHeight);

	addButton(
		Spark::TrValue("Close", "Закрыть", "Schließen"),
		[this] { closeBox(); });
	addLeftButton(
		Spark::TrValue("Copy", "Копировать", "Kopieren"),
		[this] {
			if (_copyText.isEmpty()) {
				showToast(Spark::Tr(
					"History is still loading.",
					"История ещё загружается.",
					"Verlauf wird noch geladen."));
				return;
			}
			if (auto *clipboard = QGuiApplication::clipboard()) {
				clipboard->setText(_copyText);
				showToast(Spark::Tr(
					"Copied message history to clipboard.",
					"История сообщения скопирована в буфер обмена.",
					"Nachrichtenverlauf in die Zwischenablage kopiert."));
			}
		});

	auto content = object_ptr<::Ui::VerticalLayout>(this);
	const auto container = QPointer<::Ui::VerticalLayout>(content.data());
	setInnerWidget(std::move(content));

	if (SparkSettings::streamerMode()) {
		::Ui::AddSkip(container, st::boxMediumSkip);
		const auto notice = container->add(
			object_ptr<::Ui::FlatLabel>(
				container,
				Spark::Tr(
					"Message edit and deletion history is hidden while Streamer Mode is active.",
					"История изменений и удалений скрыта, пока активен режим стримера.",
					"Bearbeitungs- und Löschverlauf wird im Streamer-Modus ausgeblendet."),
				st::boxLabel),
			st::boxRowPadding);
		notice->setTextColorOverride(st::windowSubTextFg->c);
		::Ui::AddSkip(container, st::boxMediumSkip);
		container->resizeToWidth(kBoxWidth);
		return;
	}

	::Ui::AddSkip(container, st::boxMediumSkip);
	const auto loading = container->add(
		object_ptr<::Ui::FlatLabel>(
			container,
			Spark::Tr(
				"Loading revision & deletion history…",
				"Загрузка истории изменений и удалений…",
				"Bearbeitungs- & Löschverlauf wird geladen…"),
			st::boxLabel),
		st::boxRowPadding);
	loading->setTextColorOverride(st::windowSubTextFg->c);
	::Ui::AddSkip(container, st::boxMediumSkip);
	container->resizeToWidth(kBoxWidth);

	const auto accountId = _accountId;
	const auto peerId = _peerId;
	const auto msgId = _msgId;
	const auto liveSnapshot = accountId
		? host(accountId).liveSnapshot(peerId, msgId)
		: host().liveSnapshot(peerId, msgId);

	struct QueryResult {
		std::vector<EditedRevision> revisions;
		std::optional<DeletedRecord> deleted;
	};

	const auto boxGuard = QPointer<RevisionsBox>(this);
	crl::async([boxGuard, container, accountId, peerId, msgId, liveSnapshot] {
		StorageQueue::instance().flush();
		QueryResult data{
			.revisions = Storage::revisionsFor(accountId, peerId, msgId),
			.deleted = Storage::deletedMessage(accountId, peerId, msgId),
		};
		crl::on_main([
			boxGuard,
			container,
			msgId,
			liveSnapshot,
			data = std::move(data)
		]() mutable {
			if (!boxGuard || !container || SparkSettings::streamerMode()) {
				return;
			}
			container->clear();

			QString currentText;
			QString currentMedia;
			if (liveSnapshot) {
				currentText = liveSnapshot->textPlain;
				currentMedia = liveSnapshot->mediaPath;
			} else if (data.deleted) {
				currentText = data.deleted->snapshot.textPlain;
				currentMedia = data.deleted->snapshot.mediaPath;
			} else if (!data.revisions.empty()) {
				currentText = data.revisions.back().oldText;
				currentMedia = data.revisions.back().oldMediaPath;
			}

			QStringList plainSummary;
			plainSummary.push_back(
				Spark::Tr(
					"Message #%1 — %2 edit(s)%3",
					"Сообщение #%1 — правок: %2%3",
					"Nachricht #%1 — %2 Bearbeitung(en)%3")
					.arg(msgId)
					.arg(data.revisions.size())
					.arg(data.deleted
						? Spark::Tr(", deleted", ", удалено", ", gelöscht")
						: QString()));

			::Ui::AddSkip(container, st::boxLittleSkip);
			const auto meta = container->add(
				object_ptr<::Ui::FlatLabel>(
					container,
					plainSummary.front(),
					st::defaultFlatLabel),
				st::boxRowPadding);
			meta->setTextColorOverride(st::windowSubTextFg->c);
			meta->setSelectable(true);
			::Ui::AddSkip(container, st::boxLittleSkip);

			const auto emptyPlaceholder = Spark::Tr("(empty)", "(пусто)", "(leer)");
			const auto addBodyLabel = [&](
					const QString &text,
					std::optional<QColor> color = std::nullopt) {
				const auto label = container->add(
					object_ptr<::Ui::FlatLabel>(
						container,
						text.isEmpty() ? emptyPlaceholder : text,
						st::boxLabel),
					st::boxRowPadding);
				label->setSelectable(true);
				if (color) {
					label->setTextColorOverride(*color);
				}
				return label;
			};

			if (data.deleted) {
				::Ui::AddDivider(container);
				::Ui::AddSkip(container, st::boxLittleSkip);
				::Ui::AddSubsectionTitle(
					container,
					Spark::TrValue(
						"Deleted Message",
						"Удалённое сообщение",
						"Gelöschte Nachricht"));
				const auto delMeta = Spark::Tr(
					"Deleted %1%2",
					"Удалено %1%2",
					"Gelöscht %1%2")
					.arg(FormatLocalTime(data.deleted->deletedAt))
					.arg(data.deleted->isTtlExpired
						? Spark::Tr(
							" · TTL expired",
							" · срок TTL истёк",
							" · TTL abgelaufen")
						: QString());
				addBodyLabel(delMeta, st::boxTextFgError->c);
				::Ui::AddSkip(container, st::defaultVerticalListSkip);
				addBodyLabel(data.deleted->snapshot.textPlain);
				if (!data.deleted->snapshot.mediaPath.isEmpty()) {
					::Ui::AddSkip(container, st::defaultVerticalListSkip);
					addBodyLabel(
						Spark::Tr(
							"Media: %1",
							"Медиа: %1",
							"Medien: %1")
							.arg(data.deleted->snapshot.mediaPath),
						st::windowSubTextFg->c);
				}
				::Ui::AddSkip(container, st::boxLittleSkip);

				plainSummary.push_back(QString());
				plainSummary.push_back(
					Spark::Tr(
						"[Deleted] %1",
						"[Удалено] %1",
						"[Gelöscht] %1")
						.arg(delMeta));
				if (!data.deleted->snapshot.textPlain.isEmpty()) {
					plainSummary.push_back(data.deleted->snapshot.textPlain);
				}
				if (!data.deleted->snapshot.mediaPath.isEmpty()) {
					plainSummary.push_back(
						Spark::Tr(
							"Media: %1",
							"Медиа: %1",
							"Medien: %1")
							.arg(data.deleted->snapshot.mediaPath));
				}
			}

			std::vector<VersionEntry> versions;
			versions.reserve(data.revisions.size() + 1);
			for (const auto &revision : data.revisions) {
				versions.push_back(VersionEntry{
					.date = revision.editDate,
					.text = revision.oldText,
					.media = revision.oldMediaPath,
					.label = FormatLocalTime(revision.editDate),
				});
			}
			versions.push_back(VersionEntry{
				.date = 0,
				.text = currentText,
				.media = currentMedia,
				.label = Spark::Tr("Current", "Текущая", "Aktuell"),
			});

			for (std::size_t i = 0; i + 1 < versions.size(); ++i) {
				const auto &before = versions[i];
				const auto &after = versions[i + 1];
				const auto diff = ComputeLcsDiff(before.text, after.text);

				::Ui::AddDivider(container);
				::Ui::AddSkip(container, st::boxLittleSkip);
				const auto titleText = Spark::Tr(
					"Edit #%1 · %2",
					"Правка #%1 · %2",
					"Bearbeitung #%1 · %2")
					.arg(static_cast<int>(i + 1))
					.arg(before.label);
				::Ui::AddSubsectionTitle(container, rpl::single(titleText));

				plainSummary.push_back(QString());
				plainSummary.push_back(titleText);

				std::size_t lineIdx = 0;
				while (lineIdx < static_cast<std::size_t>(diff.size())) {
					const char kind = diff[static_cast<int>(lineIdx)].kind;
					QStringList grouped;
					while (lineIdx < static_cast<std::size_t>(diff.size())
						&& diff[static_cast<int>(lineIdx)].kind == kind) {
						const auto &entry = diff[static_cast<int>(lineIdx)];
						const auto prefix = (kind == '+')
							? u"+ "_q
							: (kind == '-')
							? u"- "_q
							: u"  "_q;
						grouped.push_back(prefix + entry.text);
						++lineIdx;
					}
					const auto chunk = grouped.join(QLatin1Char('\n'));
					const auto color = (kind == '+')
						? std::make_optional(st::boxTextFgGood->c)
						: (kind == '-')
						? std::make_optional(st::boxTextFgError->c)
						: std::make_optional(st::windowSubTextFg->c);
					addBodyLabel(chunk, color);
					plainSummary.push_back(chunk);
				}

				if (!before.media.isEmpty()) {
					::Ui::AddSkip(container, st::defaultVerticalListSkip);
					const auto mediaLine = Spark::Tr(
						"Previous media: %1",
						"Прежнее медиа: %1",
						"Vorherige Medien: %1")
						.arg(before.media);
					addBodyLabel(mediaLine, st::windowSubTextFg->c);
					plainSummary.push_back(mediaLine);
				}
				::Ui::AddSkip(container, st::boxLittleSkip);
			}

			::Ui::AddDivider(container);
			::Ui::AddSkip(container, st::boxLittleSkip);
			::Ui::AddSubsectionTitle(
				container,
				Spark::TrValue(
					"Current Version",
					"Текущая версия",
					"Aktuelle Version"));
			if (data.revisions.empty() && !data.deleted && currentText.isEmpty()) {
				addBodyLabel(
					Spark::Tr(
						"No archived edits or deletions for this message.",
						"Для этого сообщения нет сохранённых изменений или удалений.",
						"Keine archivierten Bearbeitungen oder Löschungen für diese Nachricht."),
					st::windowSubTextFg->c);
			} else {
				addBodyLabel(currentText);
				if (!currentMedia.isEmpty()) {
					::Ui::AddSkip(container, st::defaultVerticalListSkip);
					addBodyLabel(
						Spark::Tr(
							"Media: %1",
							"Медиа: %1",
							"Medien: %1")
							.arg(currentMedia),
						st::windowSubTextFg->c);
				}
			}
			if (data.revisions.empty()) {
				::Ui::AddSkip(container, st::defaultVerticalListSkip);
				addBodyLabel(
					Spark::Tr(
						"No archived edits for this message.",
						"Для этого сообщения нет сохранённых изменений.",
						"Keine archivierten Bearbeitungen für diese Nachricht."),
					st::windowSubTextFg->c);
			}
			::Ui::AddSkip(container, st::boxMediumSkip);

			plainSummary.push_back(QString());
			plainSummary.push_back(
				Spark::Tr("[Current]", "[Текущая]", "[Aktuell]"));
			plainSummary.push_back(
				currentText.isEmpty() ? emptyPlaceholder : currentText);
			if (!currentMedia.isEmpty()) {
				plainSummary.push_back(
					Spark::Tr(
						"Media: %1",
						"Медиа: %1",
						"Medien: %1")
						.arg(currentMedia));
			}
			boxGuard->_copyText = plainSummary.join(QLatin1Char('\n'));

			container->resizeToWidth(kBoxWidth);
		});
	});
}

#else
// ---------------------------------------------------------------------------
// Standalone Qt6 Widgets build.
// ---------------------------------------------------------------------------

RevisionsBox::~RevisionsBox() = default;

void RevisionsBox::Show(QWidget *parent, PeerId peerId, MsgId msgId) {
	Show(parent, host().activeAccountId(), peerId, msgId);
}

void RevisionsBox::Show(
		QWidget *parent,
		AccountId accountId,
		PeerId peerId,
		MsgId msgId) {
	auto *box = new RevisionsBox(parent, accountId, peerId, msgId);
	box->setAttribute(Qt::WA_DeleteOnClose, true);
	box->show();
	box->raise();
	box->activateWindow();
}

RevisionsBox::RevisionsBox(QWidget *parent, PeerId peerId, MsgId msgId)
	: RevisionsBox(parent, host().activeAccountId(), peerId, msgId) {
}

RevisionsBox::RevisionsBox(
		QWidget *parent,
		AccountId accountId,
		PeerId peerId,
		MsgId msgId)
	: QDialog(parent)
	, _accountId(accountId ? accountId : host().activeAccountId())
	, _peerId(peerId)
	, _msgId(msgId) {
	setWindowTitle(Spark::Tr(
		"Spark - Edit & Delete History",
		"Spark — История изменений и удалений",
		"Spark - Bearbeitungs- & Löschverlauf"));
	resize(760, 560);
	auto *layout = new QVBoxLayout(this);
	_browser = new QTextBrowser(this);
	_browser->setReadOnly(true);
	layout->addWidget(_browser);
	build();
}

void RevisionsBox::build() {
	_browser->setHtml(BuildHistoryHtml(_accountId, _peerId, _msgId));
}

#endif

} // namespace Ui
} // namespace Spark
