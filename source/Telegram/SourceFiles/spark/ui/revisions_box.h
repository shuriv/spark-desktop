// Spark Desktop - Module A.3: full edit & delete history for one message.
//
// SPARK_DESKTOP_BUILD derives from tdesktop's Ui::BoxContent; the standalone
// branch is a plain Qt6 QDialog. Both read Spark::Storage::revisionsFor() /
// allDeletedFor() and render an LCS-based unified diff (old text vs current,
// timestamps, deleted markers, media paths).
#pragma once

#include "spark/spark_types.h"

#if defined(SPARK_DESKTOP_BUILD)
#  include "ui/layers/box_content.h"
#  include "ui/rp_widget.h"
#else
#  include <QtWidgets/QDialog>
#endif

#include <QtCore/QString>
#include <QtCore/QVector>

class QWidget;
#if !defined(SPARK_DESKTOP_BUILD)
class QTextBrowser;
#endif

namespace Spark {
namespace Ui {

// A single line of a unified diff: ' ' = context, '-' = removed, '+' = added.
struct DiffLine {
	char kind = ' ';
	QString text;
};

// Longest-common-subsequence diff over the two texts' lines. Returns a
// complete unified edit script (never elides). Huge inputs fall back to a
// full remove/add script to bound the O(n*m) table.
[[nodiscard]] QVector<DiffLine> ComputeLcsDiff(
	const QString &oldText,
	const QString &newText);

[[nodiscard]] QString RenderUnifiedDiff(const QVector<DiffLine> &diff);

class RevisionsBox final
#if defined(SPARK_DESKTOP_BUILD)
	: public ::Ui::BoxContent
#else
	: public QDialog
#endif
{
public:
	explicit RevisionsBox(QWidget *parent, PeerId peerId, MsgId msgId);
	explicit RevisionsBox(
		QWidget *parent,
		AccountId accountId,
		PeerId peerId,
		MsgId msgId);
	~RevisionsBox() override;

	static void Show(QWidget *parent, PeerId peerId, MsgId msgId);
	static void Show(
		QWidget *parent,
		AccountId accountId,
		PeerId peerId,
		MsgId msgId);

#if defined(SPARK_DESKTOP_BUILD)
protected:
	void prepare() override;
#endif

private:
	AccountId _accountId = 0;
	PeerId _peerId = 0;
	MsgId _msgId = 0;
#if defined(SPARK_DESKTOP_BUILD)
	QString _copyText;
#else
	QTextBrowser *_browser = nullptr;
	void build();
#endif
};

} // namespace Ui
} // namespace Spark
