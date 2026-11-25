#pragma once

#include "spark/spark_types.h"

#include <QImage>
#include <QString>

class QWidget;

#if defined(SPARK_DESKTOP_BUILD)
class PeerData;
class HistoryItem;
namespace Ui {
class PopupMenu;
} // namespace Ui
namespace Window {
class SessionController;
} // namespace Window
#endif

namespace Spark::Ui {

#if defined(SPARK_DESKTOP_BUILD)
// #4 Inbox Triage / Snooze Chat
void PopulateSnoozeSubmenu(
	::Ui::PopupMenu *menu,
	Window::SessionController *controller,
	PeerData *peer);
void ShowSnoozedChatsBox(Window::SessionController *controller);

// #5 Smart Text Snippets Manager
void ShowSnippetsManagerBox(Window::SessionController *controller);

// #7 Local Offline Image OCR (Windows.Media.Ocr)
void ShowImageOcrResultBox(
	Window::SessionController *controller,
	const QImage &image,
	QWidget *fallbackParent = nullptr,
	PeerId sourcePeerId = 0,
	MsgId sourceMsgId = 0,
	TopicRootId sourceTopicRootId = 0);

// #9 Morning Briefing Cross-Chat Unread Digest
void ShowMorningBriefingBox(Window::SessionController *controller);

// #11 Built-in AI Model Hub & Hardware Speed Benchmark
void ShowAiModelHubBox(
	Window::SessionController *controller,
	QWidget *fallbackParent = nullptr);

// #21 Peer Identity & @username / Name Change History
void ShowPeerIdentityHistoryBox(
	Window::SessionController *controller,
	PeerData *peer);

// #23 Colored Peer CRM Tags Submenu
void PopulatePeerCrmTagSubmenu(
	::Ui::PopupMenu *menu,
	Window::SessionController *controller,
	PeerData *peer);

// #25 Megagroup Reply Thread Tree (Thread X-Ray)
void ShowReplyThreadTreeBox(
	Window::SessionController *controller,
	HistoryItem *seedItem);

// #28 Unified Multi-Account Unread Inbox
void ShowUnifiedUnreadInboxBox(Window::SessionController *controller);

// #29 Cross-Account Forward / Send via Another Account
void ShowSendViaAnotherAccountBox(
	Window::SessionController *controller,
	HistoryItem *item);

// #32 IDE Code Block Diff Viewer
void ShowCodeBlockDiffBox(
	Window::SessionController *controller,
	const QString &leftCode,
	const QString &leftLabel,
	const QString &rightCode,
	const QString &rightLabel);

// #33 Developer Selection Inspector (JSON / JWT / Base64 / Unix Timestamp)
void ShowDeveloperInspectorBox(
	Window::SessionController *controller,
	const QString &rawText);

// Unified Spark message context-menu builder (shared by history_view_context_menu & history_inner_widget)
void AddUnifiedSparkContextActions(
	::Ui::PopupMenu *menu,
	Window::SessionController *controller,
	HistoryItem *item,
	const QString &selectedText = QString());
#endif

} // namespace Spark::Ui
