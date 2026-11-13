// Spark Desktop - Module A.3: revision history box + LCS-based diff.
#include "spark/ui/revisions_box.h"

#include "spark/spark_host.h"
#include "spark/storage/spark_database.h"

#include <QtCore/QDateTime>
#include <QtCore/QStringList>
#include <QtCore/QTimeZone>
#include <QtWidgets/QTextBrowser>
#include <QtWidgets/QVBoxLayout>

#include <algorithm>
#include <cstddef>
#include <vector>

#if defined(SPARK_DESKTOP_BUILD)
#  include "boxes/abstract_box.h"

#  include <rpl/producer.h>
#  include <rpl/range.h>
#endif

namespace Spark {
namespace Ui {
namespace {

constexpr int kMaxDiffLines = 2000;

[[nodiscard]] QString FormatTime(TimeId seconds) {
	if (seconds <= 0) {
		return QStringLiteral("(unknown)");
	}
	return QDateTime::fromSecsSinceEpoch(seconds, QTimeZone::utc())
		.toString(Qt::ISODate);
}

// Colourised HTML rendering of a unified edit script.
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

// Builds the whole history document, shared by both renderers. All reads go
// through Spark::Storage (which serialises SQLite on the DB writer thread).
[[nodiscard]] QString BuildHistoryHtml(PeerId peerId, MsgId msgId) {
	const AccountId accountId = host().activeAccountId();
	const std::vector<EditedRevision> revisions =
		Storage::revisionsFor(accountId, peerId, msgId);
	const std::vector<DeletedRecord> deleted =
		Storage::allDeletedFor(accountId, peerId);

	QString currentText;
	QString currentMedia;
	if (const auto live = host().liveSnapshot(peerId, msgId)) {
		currentText = live->textPlain;
		currentMedia = live->mediaPath;
	} else if (!revisions.empty()) {
		currentText = revisions.back().oldText;
		currentMedia = revisions.back().oldMediaPath;
	}

	struct Version {
		TimeId date = 0;
		QString text;
		QString media;
		QString label;
	};
	std::vector<Version> versions;
	versions.reserve(revisions.size() + 1);
	for (const auto &revision : revisions) {
		versions.push_back(Version{
			revision.editDate,
			revision.oldText,
			revision.oldMediaPath,
			QStringLiteral("state before edit at %1")
				.arg(FormatTime(revision.editDate)),
		});
	}
	versions.push_back(Version{
		0, currentText, currentMedia, QStringLiteral("current text") });

	QString html = QStringLiteral(
		"<html><body><h2>Edit &amp; Delete History</h2>");
	html += QStringLiteral("<p>peer %1 &middot; msg %2</p>")
		.arg(static_cast<qlonglong>(peerId))
		.arg(static_cast<qlonglong>(msgId));

	if (revisions.empty()) {
		html += QStringLiteral(
			"<p><i>No archived edits for this message.</i></p>");
	}

	// Diff every consecutive pair of archived states, ending at the current
	// text. Each block is a complete LCS-based unified diff.
	for (std::size_t i = 0; i + 1 < versions.size(); ++i) {
		const Version &before = versions[i];
		const Version &after = versions[i + 1];
		const QVector<DiffLine> diff =
			ComputeLcsDiff(before.text, after.text);
		html += QStringLiteral("<h3>Change %1: %2 &rarr; %3</h3>")
			.arg(static_cast<int>(i + 1))
			.arg(before.label, after.label);
		html += HtmlFromDiff(diff);
		if (!before.media.isEmpty()) {
			html += QStringLiteral(
				"<p><i>old media path: %1</i></p>")
				.arg(before.media.toHtmlEscaped());
		}
		html += QStringLiteral("<p><i>edit date: %1</i></p>")
			.arg(FormatTime(after.date));
	}

	html += QStringLiteral("<h3>Current text</h3><pre "
		"style='white-space:pre-wrap'>%1</pre>")
		.arg(currentText.toHtmlEscaped());
	if (!currentMedia.isEmpty()) {
		html += QStringLiteral("<p><i>media path: %1</i></p>")
			.arg(currentMedia.toHtmlEscaped());
	}

	// Deleted markers: every archived deletion whose snapshot belongs to this
	// message id (including TTL expirations).
	int deletionCount = 0;
	for (const auto &record : deleted) {
		if (record.snapshot.msgId != msgId) {
			continue;
		}
		++deletionCount;
		html += QStringLiteral(
			"<h3 style='color:#b00'>Deleted at %1</h3>")
			.arg(FormatTime(record.deletedAt));
		html += QStringLiteral(
			"<p>TTL expired: %1<br>deleted text: %2<br>media path: %3</p>")
			.arg(record.isTtlExpired
					? QStringLiteral("yes")
					: QStringLiteral("no"),
				record.snapshot.textPlain.toHtmlEscaped(),
				record.snapshot.mediaPath.toHtmlEscaped());
	}
	if (deletionCount == 0) {
		html += QStringLiteral(
			"<p><i>No archived deletion for this message.</i></p>");
	}
	html += QStringLiteral("</body></html>");
	return html;
}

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
// tdesktop build: BoxContent hosting a read-only diff browser.
// ---------------------------------------------------------------------------

RevisionsBox::~RevisionsBox() = default;

RevisionsBox::RevisionsBox(QWidget *, PeerId peerId, MsgId msgId)
: _peerId(peerId)
, _msgId(msgId) {
}

void RevisionsBox::Show(QWidget *, PeerId peerId, MsgId msgId) {
	::Ui::show(Box<RevisionsBox>(peerId, msgId));
}

void RevisionsBox::prepare() {
	setTitle(rpl::single(QStringLiteral(
		"Spark - Edit & Delete History")));
	setDimensions(760, 560);
	auto content = object_ptr<::Ui::RpWidget>(this);
	auto *layout = new QVBoxLayout(content.data());
	auto *browser = new QTextBrowser(content.data());
	browser->setReadOnly(true);
	browser->setHtml(BuildHistoryHtml(_peerId, _msgId));
	layout->addWidget(browser);
	setInnerWidget(std::move(content));
}

#else
// ---------------------------------------------------------------------------
// Standalone Qt6 Widgets build.
// ---------------------------------------------------------------------------

RevisionsBox::~RevisionsBox() = default;

void RevisionsBox::Show(QWidget *parent, PeerId peerId, MsgId msgId) {
	auto *box = new RevisionsBox(parent, peerId, msgId);
	box->setAttribute(Qt::WA_DeleteOnClose, true);
	box->show();
	box->raise();
	box->activateWindow();
}

RevisionsBox::RevisionsBox(QWidget *parent, PeerId peerId, MsgId msgId)
	: QDialog(parent)
	, _peerId(peerId)
	, _msgId(msgId) {
	setWindowTitle(QStringLiteral("Spark - Edit & Delete History"));
	resize(760, 560);
	auto *layout = new QVBoxLayout(this);
	_browser = new QTextBrowser(this);
	_browser->setReadOnly(true);
	layout->addWidget(_browser);
	build();
}

void RevisionsBox::build() {
	_browser->setHtml(BuildHistoryHtml(_peerId, _msgId));
}

#endif

} // namespace Ui
} // namespace Spark
