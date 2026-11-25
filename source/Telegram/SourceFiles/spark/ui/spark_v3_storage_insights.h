// Spark Desktop 3.0 - Storage X-Ray (#4), Local Live Dual-Language Mode (#5),
// and Offline Chat Insights Dashboard (#9).
#pragma once

#include "spark/spark_types.h"

#include <QtCore/QString>

#include <functional>

#if defined(SPARK_DESKTOP_BUILD)
#include <rpl/producer.h>

class PeerData;
class HistoryItem;
namespace Window {
class SessionController;
} // namespace Window

namespace Spark::Ui {

// #4 Storage X-Ray & Selective Cleanup
void ShowStorageXrayBox(Window::SessionController *controller);

// #5 Local Live Dual-Language Mode (Dedicated local-AI bilingual mode; never repurposes upstream cloud TranslateBar)
[[nodiscard]] bool IsLiveDualLangEnabled(AccountId accountId, PeerId peerId);
void SetLiveDualLangEnabled(AccountId accountId, PeerId peerId, bool enabled);
void ToggleLiveDualLangForPeer(
	Window::SessionController *controller,
	PeerData *peer);
[[nodiscard]] rpl::producer<PeerId> LiveDualLangChanged();
void RequestLiveDualLangTranslation(
	AccountId accountId,
	PeerId peerId,
	MsgId msgId,
	const QString &sourceText,
	std::function<void(QString)> onTranslated);
void ShowLiveDualLangPanelBox(
	Window::SessionController *controller,
	PeerData *peer);

// #9 Offline Chat Insights Dashboard + PNG Card Export
void ShowChatInsightsBox(
	Window::SessionController *controller,
	PeerData *peer = nullptr);

} // namespace Spark::Ui
#endif // SPARK_DESKTOP_BUILD
