// Spark Desktop 3.0 - Spark Workspaces , Visual Hotkey Remapper
// Custom VIP/Radar Sounds & Focus Mode Timer
// Plugin Dev Console + Hot-Reload , and Spark Setup Wizard .
#pragma once

#include "spark/spark_types.h"

#include <QtCore/QString>
#include <QtCore/QVector>

#if defined(SPARK_DESKTOP_BUILD)
#include <rpl/producer.h>

class PeerData;
namespace Window {
class SessionController;
} // namespace Window

namespace Spark::Ui {

struct SparkHotkeyEntry {
	QString actionId;
	QString defaultKey;
	QString labelEn;
	QString labelRu;
	QString labelDe;
};

// Spark Workspaces (1-click profile switcher
void ShowWorkspacesBox(Window::SessionController *controller);

// Visual Hotkey Remapper
[[nodiscard]] QVector<SparkHotkeyEntry> SparkHotkeyCatalog();
void ShowHotkeyRemapperBox(Window::SessionController *controller);
void RefreshAllSparkHotkeys();

// Custom VIP / Radar Notification Sounds & Focus Mode Pomodoro Timer
void ShowSoundsAndFocusBox(
	Window::SessionController *controller,
	PeerData *focusPeer = nullptr);
[[nodiscard]] bool IsFocusModeActive();
[[nodiscard]] qint64 FocusModeRemainingSeconds();
[[nodiscard]] bool ShouldSuppressNotificationInFocusMode(
	AccountId accountId,
	PeerId peerId);
[[nodiscard]] QString CustomPeerSoundPath(AccountId accountId, PeerId peerId);
void SetCustomPeerSoundPath(
	AccountId accountId,
	PeerId peerId,
	const QString &filePath);
[[nodiscard]] QString CustomRadarSoundPath();
void SetCustomRadarSoundPath(const QString &filePath);
[[nodiscard]] bool PlayCustomSoundFile(const QString &filePath);
[[nodiscard]] bool TryPlayCustomSparkSound(AccountId accountId, PeerId peerId);
[[nodiscard]] rpl::producer<> FocusModeChanged();

// Plugin Dev Console + Hot-Reload Watcher
void ShowPluginDevConsoleBox(Window::SessionController *controller);
[[nodiscard]] bool IsPluginHotReloadEnabled();
void SetPluginHotReloadEnabled(bool enabled);
void EnsurePluginHotReloadWatcher();

// Spark Setup Wizard (3-step first-run onboarding & quick configurator
void ShowSparkSetupWizardBox(
	Window::SessionController *controller,
	bool markCompletedOnFinish = true);
void MaybeShowFirstRunWizard(Window::SessionController *controller);

} // namespace Spark::Ui
#endif // SPARK_DESKTOP_BUILD
