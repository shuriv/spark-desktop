// Spark Desktop - Global Font Manager dialog (UI & Monospace selector,
// Cyrillic filter, static font catalog downloads, local .ttf/.otf import, live preview).
#pragma once

class QWidget;

namespace Window {
class SessionController;
} // namespace Window

namespace Spark::Ui {

#if defined(SPARK_DESKTOP_BUILD)

void ShowFontManagerBox(
	Window::SessionController *controller,
	QWidget *fallbackParent = nullptr);

#endif // SPARK_DESKTOP_BUILD

} // namespace Spark::Ui
