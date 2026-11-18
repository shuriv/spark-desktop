#pragma once

#include "spark/ai/spark_ai_engine.h"
#include "spark/spark_types.h"

#include <QtCore/QPointer>
#include <QtCore/QString>
#include <QtCore/QVector>
#include <QtGui/QShortcut>
#include <rpl/lifetime.h>

#if defined(SPARK_DESKTOP_BUILD)
#include "data/data_msg_id.h"
#include "ui/layers/box_content.h"
#else
#include <QtWidgets/QDialog>
#endif

#include <memory>

class HistoryItem;
class QLineEdit;
class QListWidget;
class QLabel;
class QTimer;
class QWidget;

#if defined(SPARK_DESKTOP_BUILD)
namespace Ui {
class PopupMenu;
} // namespace Ui

namespace Window {
class SessionController;
} // namespace Window
#endif

namespace Spark::Ui {

class CommandPaletteBox final
#if defined(SPARK_DESKTOP_BUILD)
	: public ::Ui::BoxContent
#else
	: public QDialog
#endif
{
public:
	explicit CommandPaletteBox(QWidget *parent, AccountId accountId = 0);
	~CommandPaletteBox() override;
	static void Show(QWidget *parent);
	static void Show(QWidget *parent, AccountId accountId);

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
void ShowLocalTranscription(
	QWidget *parent,
	AccountId accountId,
	const QString &mediaPath);

#if defined(SPARK_DESKTOP_BUILD)
void ShowSparkComposerAiMenu(
	not_null<Window::SessionController*> controller,
	QWidget *anchor,
	Fn<QString()> readDraft,
	Fn<void(QString)> applyDraft,
	PeerId peerId,
	TopicRootId topicRootId);
void ShowSparkItemTranscription(
	not_null<Window::SessionController*> controller,
	FullMsgId itemId);
void ShowSparkMessageAiAction(
	not_null<Window::SessionController*> controller,
	const QString &text,
	const QString &actionKind,
	const QString &targetLanguage = {});
void ShowSparkMessageMetadataBox(
	not_null<Window::SessionController*> controller,
	FullMsgId itemId);
void RepeatSparkMessage(
	not_null<Window::SessionController*> controller,
	FullMsgId itemId);
void AddSparkMessageContextActions(
	not_null<::Ui::PopupMenu*> menu,
	not_null<Window::SessionController*> controller,
	not_null<HistoryItem*> item);
#endif

} // namespace Spark::Ui
