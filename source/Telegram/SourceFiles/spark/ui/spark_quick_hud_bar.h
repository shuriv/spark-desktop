// Spark Desktop - Monochrome vector Quick HUD bottom bar (5 native style::icon buttons,
// zero color emojis, no Streamer Blur button).
#pragma once

#include "ui/rp_widget.h"

namespace Window {
class SessionController;
} // namespace Window

namespace Spark::Ui {

#if defined(SPARK_DESKTOP_BUILD)

class QuickHudBar final : public ::Ui::RpWidget {
public:
	// Pass controller = nullptr for session-free visual gallery preview rendering.
	QuickHudBar(QWidget *parent, Window::SessionController *controller);

	void refreshState();

	// Overrides displayed preview state when controller == nullptr (visual gallery).
	void setPreviewCounts(bool ghostActive, int radarCount, int snoozeCount, int unreadTotal);

protected:
	void paintEvent(QPaintEvent *e) override;
	void mouseMoveEvent(QMouseEvent *e) override;
	void leaveEventHook(QEvent *e) override;
	void mouseReleaseEvent(QMouseEvent *e) override;

private:
	[[nodiscard]] int indexAt(QPoint pt) const;
	[[nodiscard]] QString tooltipFor(int index) const;
	[[nodiscard]] int badgeCountFor(int index) const;
	[[nodiscard]] bool isActiveFor(int index) const;

	Window::SessionController *_controller = nullptr;
	int _hovered = -1;
	bool _ghostActive = false;
	int _radarCount = 0;
	int _snoozeCount = 0;
	int _unreadTotal = 0;
};

#endif // SPARK_DESKTOP_BUILD

} // namespace Spark::Ui
