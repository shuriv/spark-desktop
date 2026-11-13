#include "spark/features/spark_url_sanitizer.h"

#include "spark/spark_settings.h"

#include "ui/text/text_entity.h"

#include "base/assertion.h"

#include <QtCore/QChar>
#include <QtCore/QString>
#include <QtCore/QStringList>
#include <QtCore/QUrl>
#include <QtCore/QUrlQuery>

namespace Spark {
namespace {

// Case-insensitive tracking-parameter classifier. `utm_*` matches by prefix;
// the well-known click identifiers match exactly.
[[nodiscard]] bool IsTrackingParam(const QString &rawKey) {
	const QString key = QUrl::fromPercentEncoding(rawKey.toUtf8()).toLower();
	if (key.startsWith(QStringLiteral("utm_"))) {
		return true;
	}
	static const QStringList kExact = {
		QStringLiteral("fbclid"),
		QStringLiteral("gclid"),
		QStringLiteral("igsh"),
		QStringLiteral("si"),
		QStringLiteral("spm"),
		QStringLiteral("yclid"),
	};
	return kExact.contains(key);
}

// The invisible / zero-width code points. Telegram's zero-width channel
// watermarks are sequences drawn from this same invisible-format range, so
// removing the whole set scrubs the watermark without touching visible text.
[[nodiscard]] bool IsZeroWidth(QChar ch) {
	switch (ch.unicode()) {
	case 0x200B: // ZERO WIDTH SPACE
	case 0x200C: // ZERO WIDTH NON-JOINER
	case 0x200D: // ZERO WIDTH JOINER
	case 0x200E: // LEFT-TO-RIGHT MARK
	case 0x200F: // RIGHT-TO-LEFT MARK
	case 0x2060: // WORD JOINER
	case 0x2061: // FUNCTION APPLICATION
	case 0x2062: // INVISIBLE TIMES
	case 0x2063: // INVISIBLE SEPARATOR
	case 0x2064: // INVISIBLE PLUS
	case 0xFEFF: // ZERO WIDTH NO-BREAK SPACE / BOM
	case 0x00AD: // SOFT HYPHEN (invisible watermark carrier)
		return true;
	default:
		return false;
	}
}

// Find the next URL token start at or after `from`, skipping matches embedded
// inside an alphanumeric word. Returns -1 when none remain.
[[nodiscard]] int FindUrlStart(const QString &text, int from) {
	const int size = text.size();
	for (int i = from; i < size; ++i) {
		const QChar c = text.at(i);
		if (c != QChar('h') && c != QChar('H')
			&& c != QChar('w') && c != QChar('W')) {
			continue;
		}
		if (i > 0 && text.at(i - 1).isLetterOrNumber()) {
			continue;
		}
		const int remaining = size - i;
		if (remaining >= 8
			&& text.mid(i, 8).compare(
				QStringLiteral("https://"), Qt::CaseInsensitive) == 0) {
			return i;
		}
		if (remaining >= 7
			&& text.mid(i, 7).compare(
				QStringLiteral("http://"), Qt::CaseInsensitive) == 0) {
			return i;
		}
		if (remaining >= 4
			&& text.mid(i, 4).compare(
				QStringLiteral("www."), Qt::CaseInsensitive) == 0) {
			return i;
		}
	}
	return -1;
}

// End of a URL token: the next whitespace, with trailing prose punctuation
// trimmed (leaving '.' and ':' intact so domains/ports are not damaged).
[[nodiscard]] int UrlEnd(const QString &text, int start) {
	const int size = text.size();
	int end = start;
	while (end < size && !text.at(end).isSpace()) {
		++end;
	}
	const auto isTrailing = [](QChar c) {
		return c == QChar(')') || c == QChar(']') || c == QChar('}')
			|| c == QChar(',') || c == QChar(';') || c == QChar('!')
			|| c == QChar('?') || c == QChar('"') || c == QChar('\'');
	};
	while (end > start && isTrailing(text.at(end - 1))) {
		--end;
	}
	return end;
}

// Rewrite a single URL token's query string without going through QUrl (so the
// original scheme/host/percent-encoding is preserved byte-for-byte).
[[nodiscard]] QString SanitizeToken(const QString &token) {
	const int q = token.indexOf(QChar('?'));
	if (q < 0) {
		return token;
	}
	const int frag = token.indexOf(QChar('#'), q + 1);
	const int queryEnd = (frag < 0) ? token.size() : frag;
	const QString query = token.mid(q + 1, queryEnd - (q + 1));
	const QString fragment = (frag < 0) ? QString() : token.mid(frag);
	const QStringList pairs = query.split(QChar('&'), Qt::SkipEmptyParts);

	QStringList kept;
	for (const QString &pair : pairs) {
		const int eq = pair.indexOf(QChar('='));
		const QString key = (eq < 0) ? pair : pair.left(eq);
		if (IsTrackingParam(key)) {
			continue;
		}
		kept.append(pair);
	}

	if (kept.isEmpty()) {
		// Drop the now-empty '?' but keep any fragment.
		return token.left(q) + fragment;
	}
	return token.left(q + 1) + kept.join(QChar('&')) + fragment;
}

// `mapping[i]` is the source index of result character i; removed characters
// when `removedCount` is non-zero.
struct TextRewrite {
	QString text;
	std::vector<int> mapping;
	int removedCount = 0;

	[[nodiscard]] bool changed() const noexcept {
		return removedCount != 0;
	}
};

[[nodiscard]] TextRewrite StripZeroWidth(const QString &text) {
	TextRewrite result;
	result.text.reserve(text.size());
	for (int i = 0, size = text.size(); i != size; ++i) {
		if (IsZeroWidth(text.at(i))) {
			++result.removedCount;
			continue;
		}
		result.mapping.push_back(i);
		result.text.append(text.at(i));
	}
	return result;
}

[[nodiscard]] TextRewrite SanitizeUrls(const QString &text) {
	TextRewrite result;
	result.text.reserve(text.size());
	int pos = 0;
	const int size = text.size();
	while (pos < size) {
		const int urlStart = FindUrlStart(text, pos);
		if (urlStart < 0) {
			for (int i = pos; i != size; ++i) {
				result.mapping.push_back(i);
			}
			result.text.append(text.mid(pos));
			break;
		}
		for (int i = pos; i != urlStart; ++i) {
			result.mapping.push_back(i);
		}
		result.text.append(text.mid(pos, urlStart - pos));
		const int urlEnd = UrlEnd(text, urlStart);
		const auto token = SanitizeToken(
			text.mid(urlStart, urlEnd - urlStart));
		if (token.isEmpty()) {
			result.removedCount += (urlEnd - urlStart);
		} else {
			for (int i = 0, count = token.size(); i != count; ++i) {
				result.mapping.push_back(urlStart);
			}
			if (token.size() < urlEnd - urlStart) {
				result.removedCount += (urlEnd - urlStart) - token.size();
			}
			result.text.append(token);
		}
		pos = urlEnd;
	}
	return result;
}

// Chains two rewrites: character i of the final text came from
// `second.mapping[i]` of the intermediate text, which came from
// `first.mapping[...]` of the original text.
[[nodiscard]] TextRewrite ChainRewrite(
		const TextRewrite &first,
		const TextRewrite &second) {
	TextRewrite result;
	result.text = second.text;
	result.removedCount = first.removedCount + second.removedCount;
	result.mapping.reserve(second.mapping.size());
	for (const auto index : second.mapping) {
		result.mapping.push_back(
			(index >= 0 && index < int(first.mapping.size()))
			? first.mapping[index]
			: 0);
	}
	return result;
}

// Remaps entities onto a rewritten text within the ORIGINAL index space, so
// entities may be adjusted in any order. An entity whose characters were all
// removed is dropped; a partially removed one is shortened.
void ExtendEntitiesForRewrite(
		EntitiesInText &entities,
		int originalLength,
		const std::vector<int> &mapping) {
	if (entities.isEmpty()) {
		return;
	}
	// Entity offsets are ascending, so both iterators move only forward.
	auto index = 0;
	auto offset = 0;
	auto bounds = std::vector<std::pair<int, int>>(
		entities.size(),
		std::pair<int, int>{ 0, 0 });
	for (auto i = 0, count = int(entities.size()); i != count; ++i) {
		const auto start = entities[i].offset();
		const auto end = start + entities[i].length();
		while (offset < start && offset < originalLength) {
			if (index < int(mapping.size()) && mapping[index] == offset) {
				++index;
			}
			++offset;
		}
		const auto startIndex = index;
		while (offset < end && offset < originalLength) {
			if (index < int(mapping.size()) && mapping[index] == offset) {
				++index;
			}
			++offset;
		}
		bounds[i] = { startIndex, index };
	}
	for (auto i = 0, count = int(entities.size()); i != count; ++i) {
		const auto [start, end] = bounds[i];
		entities[i] = EntityInText(
			entities[i].type(),
			start,
			end - start,
			entities[i].data());
	}
	for (auto i = entities.size(); i != 0;) {
		--i;
		if (entities[i].length() <= 0) {
			entities.removeAt(i);
		}
	}
}

} // namespace

QUrl Spark::sanitizeUrl(const QUrl &url) {
	if (!SparkSettings::sanitizeUrls()) {
		return url;
	}
	QUrl result = url;
	QUrlQuery query(result);
	const auto items = query.queryItems(QUrl::FullyDecoded);
	QUrlQuery cleaned;
	bool removed = false;
	for (const auto &item : items) {
		if (IsTrackingParam(item.first)) {
			removed = true;
			continue;
		}
		cleaned.addQueryItem(item.first, item.second);
	}
	if (removed) {
		result.setQuery(cleaned);
	}
	return result;
}

QString Spark::sanitizeUrlText(const QString &text) {
	// First scrub invisible watermark characters (respects its own setting),
	// then rewrite tracking parameters in every embedded URL.
	QString result = stripZeroWidthWatermarks(text);
	if (!SparkSettings::sanitizeUrls()) {
		return result;
	}
	return SanitizeUrls(result).text;
}

QString Spark::stripZeroWidthWatermarks(const QString &text) {
	if (!SparkSettings::stripZeroWidthWatermarks()) {
		return text;
	}
	return StripZeroWidth(text).text;
}

TextWithEntities Spark::sanitizeOutgoing(const TextWithEntities &text) {
	if (text.entities.isEmpty()) {
		return { sanitizeUrlText(text.text), EntitiesInText() };
	}
	const auto original = text.text;
	auto rewrite = StripZeroWidth(original);
	if (SparkSettings::sanitizeUrls()) {
		rewrite = ChainRewrite(rewrite, SanitizeUrls(rewrite.text));
	}
	if (!rewrite.changed()) {
		return text;
	}
	auto result = TextWithEntities{ rewrite.text, text.entities };
	ExtendEntitiesForRewrite(
		result.entities,
		original.size(),
		rewrite.mapping);
	return result;
}

} // namespace Spark
