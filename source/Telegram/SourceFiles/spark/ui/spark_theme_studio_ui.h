// Spark Desktop - Theme & Wallpaper Studio 3.0 UI dialog.
#pragma once

class QWidget;

namespace Window {
class SessionController;
} // namespace Window

namespace Spark::Ui {

#if defined(SPARK_DESKTOP_BUILD)
void ShowThemeStudioBox(
	Window::SessionController *controller,
	QWidget *fallbackParent = nullptr);
#endif // SPARK_DESKTOP_BUILD

} // namespace Spark::Ui
