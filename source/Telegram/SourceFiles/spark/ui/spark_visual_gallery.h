// Spark Desktop - Zero-login visual self-verification dump mode (--spark-visual-dump <dir>).
// Captures real rendered PNGs of pre-login Spark dialogs plus a session-free UI Surface Gallery
// (FloatingPill/DockedBar composer, EmojiButton, PinnedBar, UnreadBar, QuickHudBar, PopupMenu, UnifiedInbox).
#pragma once

#include <QtCore/QString>

namespace Spark::Ui {

#if defined(SPARK_DESKTOP_BUILD)

// Returns the dump directory if --spark-visual-dump <dir> or SPARK_VISUAL_DUMP_DIR is set.
[[nodiscard]] QString VisualDumpDirFromArgs();

// Schedules deterministic screenshot capture + crash-safe wallpaper probes and exits cleanly.
void ScheduleVisualDumpMode(const QString &outputDir);

#endif // SPARK_DESKTOP_BUILD

} // namespace Spark::Ui
