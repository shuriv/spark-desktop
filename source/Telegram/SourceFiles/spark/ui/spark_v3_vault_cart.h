// Spark Desktop 3.0 - Anti-Delete & TTL Media Vault
// Multi-Chat Quote Cart , Floating Scratchpad
// and Screen Region OCR & Translator .
#pragma once

#include "spark/spark_types.h"

#include <QtCore/QString>

#if defined(SPARK_DESKTOP_BUILD)
#include <rpl/producer.h>

class PeerData;
class HistoryItem;
namespace Window {
class SessionController;
} // namespace Window

namespace Spark::Ui {

// Anti-Delete & TTL Media Vault Gallery
void ShowAntiDeleteVaultBox(
	Window::SessionController *controller,
	PeerData *filterPeer = nullptr);

// Multi-Chat Quote Cart
void AddMessageToQuoteCart(
	Window::SessionController *controller,
	HistoryItem *item);
void ShowQuoteCartBox(Window::SessionController *controller);
[[nodiscard]] int QuoteCartCount(AccountId accountId);
[[nodiscard]] rpl::producer<int> QuoteCartCountChanged();

// Floating Always-on-Top Scratchpad (Ctrl+Shift+N
void ToggleFloatingScratchpad(Window::SessionController *controller);

// Screen Region OCR & Translator (Ctrl+Shift+O
void StartScreenRegionOcr(Window::SessionController *controller);

} // namespace Spark::Ui
#endif // SPARK_DESKTOP_BUILD
