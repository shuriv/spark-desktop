// Spark Desktop - Module E: URL / zero-width-watermark sanitizer.
// Pure Qt: URL tokens are located with an explicit scanner and query strings
// are rewritten pair-by-pair. No regular expressions are used.
#pragma once

#include "ui/text/text_entity.h"

#include <QtCore/QString>
#include <QtCore/QUrl>

namespace Spark {

// Strips utm_* and the common click identifiers from a QUrl's query.
[[nodiscard]] QUrl sanitizeUrl(const QUrl &url);

// Removes zero-width watermarks and sanitizes every URL embedded in free text.
[[nodiscard]] QString sanitizeUrlText(const QString &text);

// Removes U+200B/200C/200D/200E/200F/2060/2061-2064/FEFF/00AD and the
// invisible carriers Telegram uses for zero-width channel watermarks.
[[nodiscard]] QString stripZeroWidthWatermarks(const QString &text);

// The sanitizer as it is applied to outgoing content: the same two passes as
// sanitizeUrlText(), with every entity remapped onto the resulting text so the
// formatting, custom emoji and links survive unchanged in meaning. Applied at
// the typed send/edit boundaries only, never to incoming text.
[[nodiscard]] TextWithEntities sanitizeOutgoing(const TextWithEntities &text);

} // namespace Spark
