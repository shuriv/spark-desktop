// Spark Desktop - Native UI: Radar, Drip Queue, Audio Mini-Player
// Voice/Round-Video File Injection, 2/3-Pane Window Tiling & Material Settings.
#pragma once

#include "spark/spark_fwd.h"

#if defined(SPARK_DESKTOP_BUILD)
#include "base/basic_types.h"

#include <QtCore/QString>

class PeerData;

namespace Window {
class SessionController;
} // namespace Window

namespace Spark::Ui {

// Mention & Keyword Radar Unified Feed + Rule Manager
void ShowRadarFeedBox(not_null<Window::SessionController*> controller);

// Bounded Flood-Wait-Safe Drip Queue for Text Messages
void ShowDripSendBox(
	not_null<Window::SessionController*> controller,
	PeerId peerId,
	const QString &initialText = {});
[[nodiscard]] bool HasActiveDripQueue(AccountId accountId);
void CancelActiveDripQueue(AccountId accountId);

// Floating Always-on-Top Audio / Voice / Music Mini-Player
void ShowAudioMiniPlayer();
void ToggleAudioMiniPlayer();
[[nodiscard]] bool IsAudioMiniPlayerVisible();

// Windows 11 Backdrop Material & Monospace Font Box
void ShowAppearanceMaterialAndMonoBox(
	not_null<Window::SessionController*> controller);

// Send Local Audio / Video File as Voice Message or Round Video Note
void SendFileAsVoiceOrVideoNote(
	not_null<Window::SessionController*> controller,
	PeerId peerId,
	bool roundVideo);

// 2-Pane / 3-Pane Desktop Chat Window Tiling
void TileSparkWindows(
	not_null<Window::SessionController*> controller,
	int panes,
	PeerData *extraPeer = nullptr);

} // namespace Spark::Ui

#endif // SPARK_DESKTOP_BUILD
