// Spark Desktop - Module E: Ctrl+K / Cmd+K command palette + global hotkeys.
//
// Two build shapes:
//  * SPARK_DESKTOP_BUILD: CommandPaletteBox derives from tdesktop's
//    Ui::BoxContent and builds its content with native Ui::VerticalLayout /
//    Ui::InputField helpers.
//  * standalone (#else): plain Qt6 Widgets (QDialog, QVBoxLayout, QLineEdit,
//    QListWidget, QShortcut). No Ui:: header is referenced in this branch, so
//    the file compiles against a bare Qt6 Widgets installation.
#pragma once

#include "spark/spark_types.h"

#include <QShortcut>

#if defined(SPARK_DESKTOP_BUILD)
#  include "ui/layers/box_content.h"
#  include "ui/wrap/vertical_layout.h"
#  include "ui/wrap/slide_wrap.h"
#  include "ui/widgets/fields/input_field.h"
#  include "ui/widgets/buttons.h"
#else
#  include <QtWidgets/QDialog>
#  include <QtWidgets/QLabel>
#  include <QtWidgets/QLineEdit>
#  include <QtWidgets/QListWidget>
#  include <QtWidgets/QTextBrowser>
#  include <QtWidgets/QVBoxLayout>
#endif

#include <QtCore/QString>
#include <QtCore/QVector>

#include <rpl/event_stream.h>
#include <rpl/lifetime.h>
#include <rpl/producer.h>

#include <atomic>
#include <memory>

class QTimer;
class QWidget;

namespace Spark {
namespace Ui {

class CommandPaletteBox final
#if defined(SPARK_DESKTOP_BUILD)
	: public ::Ui::BoxContent
#else
	: public QDialog
#endif
{
public:
	explicit CommandPaletteBox(QWidget *parent);
	~CommandPaletteBox() override;

	// Modeless, self-owning overlay. Ctrl+K / Cmd+K is wired by
	// registerSparkHotkeys(); tdesktop shows it through Ui::show().
	static void Show(QWidget *parent);

#if defined(SPARK_DESKTOP_BUILD)
protected:
	void prepare() override;
#endif

private:
#if defined(SPARK_DESKTOP_BUILD)
	class DesktopPrivate;
	std::unique_ptr<DesktopPrivate> _d;
#else
	QVBoxLayout *_layout = nullptr;
	QLineEdit *_input = nullptr;
	QListWidget *_results = nullptr;
	QLabel *_hint = nullptr;
	QTextBrowser *_digestView = nullptr;
	QTimer *_debounce = nullptr;
	std::atomic<int> _searchGeneration{ 0 };
	QVector<SearchHit> _lastHits;
	QString _lastQuery;

	void rebuild(const QString &query);
	void onQueryChanged(const QString &text);
	void triggerSearch(const QString &query);
	void applyHits(const QVector<SearchHit> &hits, int generation);
	void activateResult(int row);
	void showDigest();
	void togglePlugin(const QString &pluginId);
#endif
};

// Owns the four global hotkeys and the Streamer/Panic state machine. Created
// once per main window by registerSparkHotkeys() and parented to it.
class StreamerModeController final : public QObject {
public:
	explicit StreamerModeController(QWidget *mainWindow);
	~StreamerModeController() override;

	[[nodiscard]] bool streamerActive() const noexcept;

	void showPalette();
	void toggleStreamer();
	void translateDraft();
	void rewriteDraft();

private:
	QWidget *_mainWindow = nullptr;
	bool _streamerActive = false;
	rpl::lifetime _composerLifetime;
};

// Install Ctrl+K palette, Ctrl+Shift+H streamer, Ctrl+Shift+T translate and
// Ctrl+Shift+R rewrite shortcuts on `mainWindow`. Idempotent.
void registerSparkHotkeys(QWidget *mainWindow);

} // namespace Ui
} // namespace Spark
