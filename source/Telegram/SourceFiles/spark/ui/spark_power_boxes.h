// Spark Desktop - Native Telegram UI boxes for Power Tools & Productivity.
#pragma once

#include "spark/spark_fwd.h"

#if defined(SPARK_DESKTOP_BUILD)
#include "base/basic_types.h"

#include <QtCore/QString>

#include <functional>
#include <vector>

class HistoryItem;
class PeerData;

namespace Window {
class SessionController;
} // namespace Window

namespace Spark::Ui {

void ShowMessageShotBox(
	not_null<Window::SessionController*> controller,
	not_null<HistoryItem*> item);

void ShowMessageShotForItems(
	not_null<Window::SessionController*> controller,
	std::vector<not_null<HistoryItem*>> items);

void ShowLocalBookmarksBox(
	not_null<Window::SessionController*> controller);

void ShowPeerStickyNoteBox(
	not_null<Window::SessionController*> controller,
	not_null<PeerData*> peer);

void ShowRemindMeBox(
	not_null<Window::SessionController*> controller,
	not_null<HistoryItem*> item);

void ShowSpamAndShadowbanBox(
	not_null<Window::SessionController*> controller);

void ShowMathEvaluatorBox(
	not_null<Window::SessionController*> controller,
	const QString &initialExpr = {},
	std::function<void(const QString &)> insertCallback = nullptr);

void ShowDeviceModelBox(
	not_null<Window::SessionController*> controller);

void ShowBackupRestoreBox(
	not_null<Window::SessionController*> controller);

void ShowExportChatArchiveBox(
	not_null<Window::SessionController*> controller,
	not_null<PeerData*> peer);

void SaveOrResendProtectedItemLocally(
	not_null<Window::SessionController*> controller,
	not_null<HistoryItem*> item,
	bool resendToCurrentChat);

} // namespace Spark::Ui

#endif // SPARK_DESKTOP_BUILD
