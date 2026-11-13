#pragma once

#include "spark/ai/spark_ai_engine.h"
#include "spark/spark_types.h"

#include <QtCore/QPointer>
#include <QtCore/QString>
#include <QtCore/QVector>
#include <QtGui/QShortcut>
#include <rpl/lifetime.h>

#if defined(SPARK_DESKTOP_BUILD)
#include "ui/layers/box_content.h"
#else
#include <QtWidgets/QDialog>
#endif

#include <memory>

class QLineEdit;
class QListWidget;
class QLabel;
class QTimer;
class QWidget;

namespace Spark::Ui {

class CommandPaletteBox final
#if defined(SPARK_DESKTOP_BUILD)
	: public ::Ui::BoxContent
#else
	: public QDialog
#endif
{
public:
	explicit CommandPaletteBox(QWidget *parent);
	~CommandPaletteBox() override;
	static void Show(QWidget *parent);

#if defined(SPARK_DESKTOP_BUILD)
protected:
	void prepare() override;
#endif

private:
	void search(QString query);
	void digest();
	void applyHits(const QVector<SearchHit> &hits, const QString &error);
	AccountId _accountId = 0;
	QString _query;
	Ai::RequestHandle _searchRequest;
	Ai::RequestHandle _digestRequest;
	QTimer *_debounce = nullptr;
#if defined(SPARK_DESKTOP_BUILD)
	class DesktopPrivate;
	std::unique_ptr<DesktopPrivate> _d;
#else
	QLineEdit *_input = nullptr;
	QListWidget *_results = nullptr;
	QLabel *_hint = nullptr;
	QVector<SearchHit> _hits;
#endif

};

class StreamerModeController final : public QObject {
public:
	explicit StreamerModeController(QWidget *mainWindow);
	~StreamerModeController() override;
	[[nodiscard]] bool streamerActive() const noexcept;
	void showPalette();
	void toggleStreamer();
	void translateDraft();
	void rewriteDraft();

private:
	QPointer<QWidget> _mainWindow;
	Ai::RequestHandle _composerRequest;

};

void registerSparkHotkeys(QWidget *mainWindow);
void ShowLocalTranscription(QWidget *parent, AccountId accountId, const QString &mediaPath);

}
