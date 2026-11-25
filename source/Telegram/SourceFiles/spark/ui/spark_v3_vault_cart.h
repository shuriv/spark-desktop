// Spark Desktop 3.0 - Anti-Delete & TTL Media Vault (#1),
// Multi-Chat Quote Cart (#2), Floating Scratchpad (#3),
// and Screen Region OCR & Translator (#6).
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

// #1 Anti-Delete & TTL Media Vault Gallery
void ShowAntiDeleteVaultBox(
	Window::SessionController *controller,
	PeerData *filterPeer = nullptr);

// #2 Multi-Chat Quote Cart
void AddMessageToQuoteCart(
	Window::SessionController *controller,
	HistoryItem *item);
void ShowQuoteCartBox(Window::SessionController *controller);
[[nodiscard]] int QuoteCartCount(AccountId accountId);
[[nodiscard]] rpl::producer<int> QuoteCartCountChanged();

// #3 Floating Always-on-Top Scratchpad (Ctrl+Shift+N)
void ToggleFloatingScratchpad(Window::SessionController *controller);

// #6 Screen Region OCR & Translator (Ctrl+Shift+O)
void StartScreenRegionOcr(Window::SessionController *controller);

} // namespace Spark::Ui
#endif // SPARK_DESKTOP_BUILD
