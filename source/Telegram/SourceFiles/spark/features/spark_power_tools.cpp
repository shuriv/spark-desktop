#include "spark/features/spark_power_tools.h"

#include "spark/features/spark_local_premium.h"
#include "spark/features/spark_media_radar.h"
#include "spark/features/spark_nextgen.h"
#include "spark/spark_i18n.h"
#include "spark/spark_settings.h"
#include "spark/storage/spark_database.h"
#include "spark/ui/spark_theme_studio.h"

#include <sqlite3.h>

#include <QtCore/QDateTime>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QJsonParseError>
#include <QtCore/QRegularExpression>
#include <QtCore/QSettings>
#include <QtCore/QVariant>

#include <rpl/event_stream.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <limits>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace Spark {
namespace {

constexpr auto kSettingsGroup = "SparkDesktop";
constexpr auto kNoReminderDue = (std::numeric_limits<std::int64_t>::max)();
constexpr auto kMathMaxDepth = 128;

constexpr std::string_view kPowerToolsSchema = R"sql(
CREATE TABLE IF NOT EXISTS spark_shadowbans (
    account_id INTEGER NOT NULL,
    peer_id INTEGER NOT NULL,
    label TEXT NOT NULL DEFAULT '',
    created_at INTEGER NOT NULL DEFAULT 0,
    PRIMARY KEY (account_id, peer_id)
);

CREATE TABLE IF NOT EXISTS spark_spam_filters (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    pattern TEXT NOT NULL,
    is_regex INTEGER NOT NULL DEFAULT 0,
    enabled INTEGER NOT NULL DEFAULT 1,
    UNIQUE(pattern, is_regex)
);

CREATE TABLE IF NOT EXISTS spark_bookmarks (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    account_id INTEGER NOT NULL,
    peer_id INTEGER NOT NULL,
    msg_id INTEGER NOT NULL,
    sender_name TEXT NOT NULL DEFAULT '',
    peer_name TEXT NOT NULL DEFAULT '',
    text_preview TEXT NOT NULL DEFAULT '',
    msg_date INTEGER NOT NULL DEFAULT 0,
    created_at INTEGER NOT NULL DEFAULT 0,
    UNIQUE(account_id, peer_id, msg_id)
);
CREATE INDEX IF NOT EXISTS idx_spark_bookmarks_acct
    ON spark_bookmarks(account_id, created_at DESC);

CREATE TABLE IF NOT EXISTS spark_peer_notes (
    account_id INTEGER NOT NULL,
    peer_id INTEGER NOT NULL,
    note TEXT NOT NULL,
    updated_at INTEGER NOT NULL DEFAULT 0,
    PRIMARY KEY (account_id, peer_id)
);

CREATE TABLE IF NOT EXISTS spark_reminders (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    account_id INTEGER NOT NULL,
    peer_id INTEGER NOT NULL,
    msg_id INTEGER NOT NULL DEFAULT 0,
    peer_name TEXT NOT NULL DEFAULT '',
    preview_text TEXT NOT NULL DEFAULT '',
    remind_at INTEGER NOT NULL,
    fired INTEGER NOT NULL DEFAULT 0
);
CREATE INDEX IF NOT EXISTS idx_spark_reminders_due
    ON spark_reminders(fired, remind_at);
)sql";

[[nodiscard]] std::int64_t nowUnix() {
	return static_cast<std::int64_t>(QDateTime::currentSecsSinceEpoch());
}

[[nodiscard]] QString settingsFilePath() {
	if (!qEnvironmentVariable("SPARK_PROFILE_DIR").isEmpty()) {
		return SparkSettings::appDataDir() + QStringLiteral("/settings.ini");
	}
	return QSettings(
		QSettings::IniFormat,
		QSettings::UserScope,
		QStringLiteral("SparkDesktop"),
		QStringLiteral("Spark")).fileName();
}

struct SettingsStore {
	std::mutex mutex;
	QSettings store;

	SettingsStore()
	: store(settingsFilePath(), QSettings::IniFormat) {
		store.beginGroup(QString::fromUtf8(kSettingsGroup));
	}
};

SettingsStore &settingsStore() {
	static SettingsStore instance;
	return instance;
}

template <typename T>
[[nodiscard]] T readSetting(const QString &key, const T &fallback) {
	auto &s = settingsStore();
	const std::lock_guard lock(s.mutex);
	const QVariant stored = s.store.value(key, QVariant::fromValue(fallback));
	return stored.value<T>();
}

template <typename T>
void writeSetting(
		const QString &key,
		const T &value,
		const QString &aliasPublishKey = QString()) {
	{
		auto &s = settingsStore();
		const std::lock_guard lock(s.mutex);
		s.store.setValue(key, QVariant::fromValue(value));
		s.store.sync();
	}
	SparkSettings::publish(key);
	if (!aliasPublishKey.isEmpty() && aliasPublishKey != key) {
		SparkSettings::publish(aliasPublishKey);
	}
}

class Statement final {
public:
	Statement(sqlite3 *db, std::string_view sql) {
		_ok = db
			&& sqlite3_prepare_v2(
				db,
				sql.data(),
				static_cast<int>(sql.size()),
				&_stmt,
				nullptr) == SQLITE_OK;
	}

	Statement(const Statement &) = delete;
	Statement &operator=(const Statement &) = delete;

	~Statement() {
		if (_stmt) {
			sqlite3_finalize(_stmt);
		}
	}

	[[nodiscard]] bool ok() const noexcept {
		return _ok && _stmt != nullptr;
	}

	[[nodiscard]] bool bindInt(int index, std::int64_t value) {
		return sqlite3_bind_int64(
			_stmt,
			index,
			static_cast<sqlite3_int64>(value)) == SQLITE_OK;
	}

	[[nodiscard]] bool bindBool(int index, bool value) {
		return bindInt(index, value ? 1 : 0);
	}

	[[nodiscard]] bool bindText(int index, const QString &value) {
		const auto utf8 = value.toUtf8();
		return sqlite3_bind_text(
			_stmt,
			index,
			utf8.constData(),
			utf8.size(),
			SQLITE_TRANSIENT) == SQLITE_OK;
	}

	[[nodiscard]] bool stepDone() {
		return sqlite3_step(_stmt) == SQLITE_DONE;
	}

	[[nodiscard]] bool stepRow() {
		return sqlite3_step(_stmt) == SQLITE_ROW;
	}

	[[nodiscard]] std::int64_t columnInt(int index) const {
		return static_cast<std::int64_t>(sqlite3_column_int64(_stmt, index));
	}

	[[nodiscard]] QString columnString(int index) const {
		const auto *text = reinterpret_cast<const char *>(
			sqlite3_column_text(_stmt, index));
		const auto size = sqlite3_column_bytes(_stmt, index);
		return text ? QString::fromUtf8(text, size) : QString();
	}

private:
	sqlite3_stmt *_stmt = nullptr;
	bool _ok = false;
};

[[nodiscard]] bool ensureTables(sqlite3 *db) {
	return Database::execScript(db, kPowerToolsSchema);
}

[[nodiscard]] QRegularExpression compileSpamRegex(const QString &pattern) {
	return QRegularExpression(
		pattern,
		QRegularExpression::CaseInsensitiveOption
			| QRegularExpression::UseUnicodePropertiesOption);
}

struct CompiledSpamRule {
	SpamFilterRule rule;
	QRegularExpression regex;
};

struct PowerState {
	// opMutex serializes SQLite+RAM mutations. cacheMutex only guards RAM maps
	// and is NEVER held across Database::withHandle() or rpl emissions.
	std::mutex opMutex;
	std::mutex cacheMutex;

	std::atomic<bool> loaded{ false };
	std::atomic<int> shadowbanEnabledCache{ -1 };
	std::atomic<int> spamFilterEnabledCache{ -1 };
	std::atomic<std::int64_t> nextReminderUnix{ kNoReminderDue };
	std::int64_t fallbackId = 0;

	std::unordered_map<PeerKey, ShadowbanEntry> shadowbans;
	std::vector<CompiledSpamRule> spamFilters;
	std::unordered_map<PeerMsgKey, BookmarkEntry> bookmarks;
	std::unordered_map<PeerKey, QString> peerNotes;
	std::vector<ReminderEntry> reminders;
	std::unordered_map<PeerKey, PersistentActivityMode> persistentActivities;

	rpl::event_stream<> filterRulesChangedStream;
	rpl::event_stream<> bookmarksChangedStream;
};

PowerState &state() {
	static PowerState instance;
	return instance;
}

void recomputeNextReminderLocked(PowerState &s) {
	auto earliest = kNoReminderDue;
	for (const auto &entry : s.reminders) {
		if (!entry.fired && entry.remindAt < earliest) {
			earliest = entry.remindAt;
		}
	}
	s.nextReminderUnix.store(earliest, std::memory_order_release);
}

[[nodiscard]] std::int64_t nextFallbackIdLocked(PowerState &s) {
	return --s.fallbackId;
}

[[nodiscard]] bool isShadowbanFeatureEnabled() {
	auto &s = state();
	const auto cached = s.shadowbanEnabledCache.load(std::memory_order_acquire);
	if (cached >= 0) {
		return cached != 0;
	}
	const auto value = readSetting<bool>(
		QStringLiteral("Power.ShadowbanEnabled"),
		true);
	s.shadowbanEnabledCache.store(value ? 1 : 0, std::memory_order_release);
	return value;
}

[[nodiscard]] bool isSpamFilterFeatureEnabled() {
	auto &s = state();
	const auto cached = s.spamFilterEnabledCache.load(std::memory_order_acquire);
	if (cached >= 0) {
		return cached != 0;
	}
	const auto value = readSetting<bool>(
		QStringLiteral("Power.SpamFilterEnabled"),
		true);
	s.spamFilterEnabledCache.store(value ? 1 : 0, std::memory_order_release);
	return value;
}

// ---------------------------------------------------------------------------
// Recursive-descent math expression parser (#37)
// ---------------------------------------------------------------------------
class MathParser final {
public:
	explicit MathParser(std::string input)
	: _src(std::move(input)) {
	}

	[[nodiscard]] MathEvalResult evaluate() {
		skipSpaces();
		if (_pos >= _src.size()) {
			return fail(QStringLiteral("Empty expression."));
		}
		bool ok = false;
		const auto value = parseExpr(ok, 0);
		if (!ok) {
			return fail(_error);
		}
		skipSpaces();
		if (_pos < _src.size()) {
			return fail(QStringLiteral("Unexpected character '%1' at position %2.")
				.arg(QChar(_src[_pos]))
				.arg(_pos + 1));
		}
		if (!std::isfinite(value)) {
			return fail(QStringLiteral("Result is undefined or out of range."));
		}
		auto normalized = (value == 0.0) ? 0.0 : value;
		MathEvalResult result;
		result.ok = true;
		result.value = normalized;
		result.formatted = QString::number(normalized, 'g', 12);
		return result;
	}

private:
	[[nodiscard]] MathEvalResult fail(const QString &message) const {
		MathEvalResult result;
		result.ok = false;
		result.error = message;
		return result;
	}

	void setError(const QString &message) {
		if (_error.isEmpty()) {
			_error = message;
		}
	}

	void skipSpaces() {
		while (_pos < _src.size()
			&& std::isspace(static_cast<unsigned char>(_src[_pos]))) {
			++_pos;
		}
	}

	[[nodiscard]] bool matchChar(char ch) {
		skipSpaces();
		if (_pos < _src.size() && _src[_pos] == ch) {
			++_pos;
			return true;
		}
		return false;
	}

	[[nodiscard]] bool matchPowerOp() {
		skipSpaces();
		if (_pos < _src.size() && _src[_pos] == '^') {
			++_pos;
			return true;
		}
		if (_pos + 1 < _src.size()
			&& _src[_pos] == '*'
			&& _src[_pos + 1] == '*') {
			_pos += 2;
			return true;
		}
		return false;
	}

	[[nodiscard]] double parseExpr(bool &ok, int depth) {
		if (depth > kMathMaxDepth) {
			setError(QStringLiteral("Expression is too deeply nested."));
			ok = false;
			return 0.0;
		}
		auto lhs = parseTerm(ok, depth + 1);
		if (!ok) {
			return 0.0;
		}
		for (;;) {
			skipSpaces();
			if (_pos >= _src.size()) {
				break;
			}
			const auto op = _src[_pos];
			if (op != '+' && op != '-') {
				break;
			}
			++_pos;
			const auto rhs = parseTerm(ok, depth + 1);
			if (!ok) {
				return 0.0;
			}
			lhs = (op == '+') ? (lhs + rhs) : (lhs - rhs);
		}
		return lhs;
	}

	[[nodiscard]] double parseTerm(bool &ok, int depth) {
		if (depth > kMathMaxDepth) {
			setError(QStringLiteral("Expression is too deeply nested."));
			ok = false;
			return 0.0;
		}
		auto lhs = parseUnary(ok, depth + 1);
		if (!ok) {
			return 0.0;
		}
		for (;;) {
			skipSpaces();
			if (_pos >= _src.size()) {
				break;
			}
			const auto op = _src[_pos];
			if (op == '*') {
				if (_pos + 1 < _src.size() && _src[_pos + 1] == '*') {
					break;
				}
				++_pos;
				const auto rhs = parseUnary(ok, depth + 1);
				if (!ok) {
					return 0.0;
				}
				lhs *= rhs;
			} else if (op == '/') {
				++_pos;
				const auto rhs = parseUnary(ok, depth + 1);
				if (!ok) {
					return 0.0;
				}
				if (rhs == 0.0) {
					setError(QStringLiteral("Division by zero."));
					ok = false;
					return 0.0;
				}
				lhs /= rhs;
			} else if (op == '%') {
				++_pos;
				const auto rhs = parseUnary(ok, depth + 1);
				if (!ok) {
					return 0.0;
				}
				if (rhs == 0.0) {
					setError(QStringLiteral("Modulo by zero."));
					ok = false;
					return 0.0;
				}
				lhs = std::fmod(lhs, rhs);
			} else {
				break;
			}
		}
		return lhs;
	}

	[[nodiscard]] double parseUnary(bool &ok, int depth) {
		if (depth > kMathMaxDepth) {
			setError(QStringLiteral("Expression is too deeply nested."));
			ok = false;
			return 0.0;
		}
		skipSpaces();
		if (_pos < _src.size()) {
			const auto ch = _src[_pos];
			if (ch == '+') {
				++_pos;
				return parseUnary(ok, depth + 1);
			}
			if (ch == '-') {
				++_pos;
				return -parseUnary(ok, depth + 1);
			}
		}
		return parsePower(ok, depth + 1);
	}

	[[nodiscard]] double parsePower(bool &ok, int depth) {
		if (depth > kMathMaxDepth) {
			setError(QStringLiteral("Expression is too deeply nested."));
			ok = false;
			return 0.0;
		}
		const auto base = parsePrimary(ok, depth + 1);
		if (!ok) {
			return 0.0;
		}
		if (matchPowerOp()) {
			// Right-associative power, allowing unary signs on exponent (e.g. 2^-2).
			const auto exponent = parseUnary(ok, depth + 1);
			if (!ok) {
				return 0.0;
			}
			const auto value = std::pow(base, exponent);
			if (!std::isfinite(value)) {
				setError(QStringLiteral("Power result is undefined or out of range."));
				ok = false;
				return 0.0;
			}
			return value;
		}
		return base;
	}

	[[nodiscard]] double parsePrimary(bool &ok, int depth) {
		if (depth > kMathMaxDepth) {
			setError(QStringLiteral("Expression is too deeply nested."));
			ok = false;
			return 0.0;
		}
		skipSpaces();
		if (_pos >= _src.size()) {
			setError(QStringLiteral("Unexpected end of expression."));
			ok = false;
			return 0.0;
		}
		const auto ch = _src[_pos];
		if (ch == '(') {
			++_pos;
			const auto inner = parseExpr(ok, depth + 1);
			if (!ok) {
				return 0.0;
			}
			if (!matchChar(')')) {
				setError(QStringLiteral("Missing closing parenthesis ')'."));
				ok = false;
				return 0.0;
			}
			return inner;
		}
		if (std::isdigit(static_cast<unsigned char>(ch)) || ch == '.') {
			return parseNumber(ok);
		}
		if (std::isalpha(static_cast<unsigned char>(ch)) || ch == '_') {
			return parseIdentifier(ok, depth + 1);
		}
		setError(QStringLiteral("Unexpected token '%1'.").arg(QChar(ch)));
		ok = false;
		return 0.0;
	}

	[[nodiscard]] double parseNumber(bool &ok) {
		skipSpaces();
		if (_pos + 1 < _src.size() && _src[_pos] == '0') {
			const auto prefix = static_cast<char>(
				std::tolower(static_cast<unsigned char>(_src[_pos + 1])));
			if (prefix == 'x') {
				_pos += 2;
				const auto start = _pos;
				double val = 0.0;
				while (_pos < _src.size()
					&& std::isxdigit(static_cast<unsigned char>(_src[_pos]))) {
					const auto c = static_cast<char>(
						std::tolower(static_cast<unsigned char>(_src[_pos])));
					const int digit = (c >= '0' && c <= '9')
						? (c - '0')
						: (10 + (c - 'a'));
					val = val * 16.0 + static_cast<double>(digit);
					++_pos;
				}
				if (_pos == start) {
					setError(QStringLiteral("Invalid hexadecimal literal."));
					ok = false;
					return 0.0;
				}
				if (_pos < _src.size()
					&& (std::isalnum(static_cast<unsigned char>(_src[_pos]))
						|| _src[_pos] == '.')) {
					setError(QStringLiteral("Invalid character in hexadecimal literal."));
					ok = false;
					return 0.0;
				}
				ok = true;
				return val;
			}
			if (prefix == 'b') {
				_pos += 2;
				const auto start = _pos;
				double val = 0.0;
				while (_pos < _src.size()
					&& (_src[_pos] == '0' || _src[_pos] == '1')) {
					val = val * 2.0 + static_cast<double>(_src[_pos] - '0');
					++_pos;
				}
				if (_pos == start) {
					setError(QStringLiteral("Invalid binary literal."));
					ok = false;
					return 0.0;
				}
				if (_pos < _src.size()
					&& (std::isalnum(static_cast<unsigned char>(_src[_pos]))
						|| _src[_pos] == '.')) {
					setError(QStringLiteral("Invalid character in binary literal."));
					ok = false;
					return 0.0;
				}
				ok = true;
				return val;
			}
		}

		const auto start = _pos;
		auto sawDigit = false;
		while (_pos < _src.size()
			&& std::isdigit(static_cast<unsigned char>(_src[_pos]))) {
			sawDigit = true;
			++_pos;
		}
		if (_pos < _src.size() && _src[_pos] == '.') {
			++_pos;
			while (_pos < _src.size()
				&& std::isdigit(static_cast<unsigned char>(_src[_pos]))) {
				sawDigit = true;
				++_pos;
			}
		}
		if (!sawDigit) {
			setError(QStringLiteral("Invalid number."));
			ok = false;
			return 0.0;
		}
		if (_pos < _src.size() && (_src[_pos] == 'e' || _src[_pos] == 'E')) {
			++_pos;
			if (_pos < _src.size() && (_src[_pos] == '+' || _src[_pos] == '-')) {
				++_pos;
			}
			const auto expStart = _pos;
			while (_pos < _src.size()
				&& std::isdigit(static_cast<unsigned char>(_src[_pos]))) {
				++_pos;
			}
			if (_pos == expStart) {
				setError(QStringLiteral("Invalid exponent in number."));
				ok = false;
				return 0.0;
			}
		}
		const auto token = QByteArray::fromRawData(
			_src.data() + start,
			static_cast<qsizetype>(_pos - start));
		bool parseOk = false;
		const auto value = token.toDouble(&parseOk);
		if (!parseOk || !std::isfinite(value)) {
			setError(QStringLiteral("Number out of range."));
			ok = false;
			return 0.0;
		}
		ok = true;
		return value;
	}

	[[nodiscard]] double parseIdentifier(bool &ok, int depth) {
		const auto start = _pos;
		while (_pos < _src.size()
			&& (std::isalnum(static_cast<unsigned char>(_src[_pos]))
				|| _src[_pos] == '_')) {
			++_pos;
		}
		std::string name;
		name.reserve(_pos - start);
		for (auto i = start; i < _pos; ++i) {
			name.push_back(static_cast<char>(
				std::tolower(static_cast<unsigned char>(_src[i]))));
		}

		if (matchChar('(')) {
			std::vector<double> args;
			skipSpaces();
			if (_pos < _src.size() && _src[_pos] == ')') {
				++_pos;
			} else {
				for (;;) {
					const auto arg = parseExpr(ok, depth + 1);
					if (!ok) {
						return 0.0;
					}
					args.push_back(arg);
					if (matchChar(',')) {
						continue;
					}
					if (matchChar(')')) {
						break;
					}
					setError(QStringLiteral("Expected ',' or ')' in call to '%1'.")
						.arg(QString::fromStdString(name)));
					ok = false;
					return 0.0;
				}
			}
			return evalFunction(name, args, ok);
		}

		if (name == "pi") {
			ok = true;
			return 3.14159265358979323846;
		}
		if (name == "e") {
			ok = true;
			return 2.71828182845904523536;
		}
		if (name == "tau") {
			ok = true;
			return 6.28318530717958647692;
		}

		setError(QStringLiteral("Unknown identifier '%1'.")
			.arg(QString::fromStdString(name)));
		ok = false;
		return 0.0;
	}

	[[nodiscard]] double evalFunction(
			const std::string &name,
			const std::vector<double> &args,
			bool &ok) {
		const auto requireCount = [&](std::size_t count) -> bool {
			if (args.size() != count) {
				setError(QStringLiteral("Function '%1' expects %2 argument(s).")
					.arg(QString::fromStdString(name))
					.arg(count));
				ok = false;
				return false;
			}
			return true;
		};

		double result = 0.0;
		if (name == "sqrt") {
			if (!requireCount(1)) return 0.0;
			result = std::sqrt(args[0]);
		} else if (name == "sin") {
			if (!requireCount(1)) return 0.0;
			result = std::sin(args[0]);
		} else if (name == "cos") {
			if (!requireCount(1)) return 0.0;
			result = std::cos(args[0]);
		} else if (name == "tan") {
			if (!requireCount(1)) return 0.0;
			result = std::tan(args[0]);
		} else if (name == "asin") {
			if (!requireCount(1)) return 0.0;
			result = std::asin(args[0]);
		} else if (name == "acos") {
			if (!requireCount(1)) return 0.0;
			result = std::acos(args[0]);
		} else if (name == "atan") {
			if (!requireCount(1)) return 0.0;
			result = std::atan(args[0]);
		} else if (name == "ln") {
			if (!requireCount(1)) return 0.0;
			result = std::log(args[0]);
		} else if (name == "log" || name == "log10") {
			if (!requireCount(1)) return 0.0;
			result = std::log10(args[0]);
		} else if (name == "log2") {
			if (!requireCount(1)) return 0.0;
			result = std::log2(args[0]);
		} else if (name == "abs") {
			if (!requireCount(1)) return 0.0;
			result = std::abs(args[0]);
		} else if (name == "floor") {
			if (!requireCount(1)) return 0.0;
			result = std::floor(args[0]);
		} else if (name == "ceil") {
			if (!requireCount(1)) return 0.0;
			result = std::ceil(args[0]);
		} else if (name == "round") {
			if (!requireCount(1)) return 0.0;
			result = std::round(args[0]);
		} else if (name == "min") {
			if (args.empty()) {
				setError(QStringLiteral("Function 'min' requires at least 1 argument."));
				ok = false;
				return 0.0;
			}
			result = *std::min_element(args.begin(), args.end());
		} else if (name == "max") {
			if (args.empty()) {
				setError(QStringLiteral("Function 'max' requires at least 1 argument."));
				ok = false;
				return 0.0;
			}
			result = *std::max_element(args.begin(), args.end());
		} else if (name == "pow") {
			if (!requireCount(2)) return 0.0;
			result = std::pow(args[0], args[1]);
		} else {
			setError(QStringLiteral("Unknown function '%1'.")
				.arg(QString::fromStdString(name)));
			ok = false;
			return 0.0;
		}

		if (!std::isfinite(result)) {
			setError(QStringLiteral("Function '%1' domain error.")
				.arg(QString::fromStdString(name)));
			ok = false;
			return 0.0;
		}
		ok = true;
		return result;
	}

	std::string _src;
	std::size_t _pos = 0;
	QString _error;
};

} // namespace

// ---------------------------------------------------------------------------
// Lifecycle / cache loading
// ---------------------------------------------------------------------------

void PowerTools::ensureLoaded() {
	if (!Database::instance().isOpen()) {
		return;
	}
	if (state().loaded.load(std::memory_order_acquire)) {
		return;
	}
	reloadFromDatabase();
}

void PowerTools::reloadFromDatabase() {
	if (!Database::instance().isOpen()) {
		state().loaded.store(false, std::memory_order_release);
		return;
	}

	auto &s = state();
	std::unordered_map<PeerKey, ShadowbanEntry> loadedShadowbans;
	std::vector<CompiledSpamRule> loadedFilters;
	std::unordered_map<PeerMsgKey, BookmarkEntry> loadedBookmarks;
	std::unordered_map<PeerKey, QString> loadedNotes;
	std::vector<ReminderEntry> loadedReminders;
	bool dbOk = false;

	{
		const std::lock_guard opLock(s.opMutex);
		if (!Database::instance().isOpen()) {
			return;
		}
		dbOk = Database::instance().withHandle<bool>([&](sqlite3 *db) {
			if (!db || !ensureTables(db)) {
				return false;
			}

			{
				Statement stmt(db,
					"SELECT account_id, peer_id, label, created_at FROM spark_shadowbans;");
				if (!stmt.ok()) {
					return false;
				}
				while (stmt.stepRow()) {
					ShadowbanEntry entry;
					entry.accountId = static_cast<AccountId>(stmt.columnInt(0));
					entry.peerId = static_cast<PeerId>(stmt.columnInt(1));
					entry.label = stmt.columnString(2);
					entry.createdAt = stmt.columnInt(3);
					if (entry.accountId != 0 && entry.peerId != 0) {
						loadedShadowbans.emplace(
							PeerKey{ entry.accountId, entry.peerId },
							std::move(entry));
					}
				}
			}

			{
				Statement stmt(db,
					"SELECT id, pattern, is_regex, enabled FROM spark_spam_filters ORDER BY id ASC;");
				if (!stmt.ok()) {
					return false;
				}
				while (stmt.stepRow()) {
					CompiledSpamRule compiled;
					compiled.rule.id = stmt.columnInt(0);
					compiled.rule.pattern = stmt.columnString(1);
					compiled.rule.isRegex = stmt.columnInt(2) != 0;
					compiled.rule.enabled = stmt.columnInt(3) != 0;
					if (compiled.rule.isRegex) {
						compiled.regex = compileSpamRegex(compiled.rule.pattern);
					}
					loadedFilters.push_back(std::move(compiled));
				}
			}

			{
				Statement stmt(db,
					"SELECT id, account_id, peer_id, msg_id, sender_name, peer_name, text_preview, msg_date, created_at FROM spark_bookmarks;");
				if (!stmt.ok()) {
					return false;
				}
				while (stmt.stepRow()) {
					BookmarkEntry entry;
					entry.id = stmt.columnInt(0);
					entry.accountId = static_cast<AccountId>(stmt.columnInt(1));
					entry.peerId = static_cast<PeerId>(stmt.columnInt(2));
					entry.msgId = static_cast<MsgId>(stmt.columnInt(3));
					entry.senderName = stmt.columnString(4);
					entry.peerName = stmt.columnString(5);
					entry.textPreview = stmt.columnString(6);
					entry.msgDate = stmt.columnInt(7);
					entry.createdAt = stmt.columnInt(8);
					if (entry.accountId != 0 && entry.peerId != 0 && entry.msgId != 0) {
						loadedBookmarks.emplace(
							PeerMsgKey{ entry.accountId, entry.peerId, entry.msgId },
							std::move(entry));
					}
				}
			}

			{
				Statement stmt(db,
					"SELECT account_id, peer_id, note FROM spark_peer_notes;");
				if (!stmt.ok()) {
					return false;
				}
				while (stmt.stepRow()) {
					const auto acct = static_cast<AccountId>(stmt.columnInt(0));
					const auto peer = static_cast<PeerId>(stmt.columnInt(1));
					const auto note = stmt.columnString(2);
					if (acct != 0 && peer != 0 && !note.trimmed().isEmpty()) {
						loadedNotes.emplace(PeerKey{ acct, peer }, note);
					}
				}
			}

			{
				Statement stmt(db,
					"SELECT id, account_id, peer_id, msg_id, peer_name, preview_text, remind_at, fired FROM spark_reminders WHERE fired = 0 ORDER BY remind_at ASC;");
				if (!stmt.ok()) {
					return false;
				}
				while (stmt.stepRow()) {
					ReminderEntry entry;
					entry.id = stmt.columnInt(0);
					entry.accountId = static_cast<AccountId>(stmt.columnInt(1));
					entry.peerId = static_cast<PeerId>(stmt.columnInt(2));
					entry.msgId = static_cast<MsgId>(stmt.columnInt(3));
					entry.peerName = stmt.columnString(4);
					entry.previewText = stmt.columnString(5);
					entry.remindAt = stmt.columnInt(6);
					entry.fired = stmt.columnInt(7) != 0;
					loadedReminders.push_back(std::move(entry));
				}
			}

			return true;
		});

		if (dbOk) {
			const std::lock_guard cacheLock(s.cacheMutex);
			s.shadowbans = std::move(loadedShadowbans);
			s.spamFilters = std::move(loadedFilters);
			s.bookmarks = std::move(loadedBookmarks);
			s.peerNotes = std::move(loadedNotes);
			s.reminders = std::move(loadedReminders);
			recomputeNextReminderLocked(s);
			s.loaded.store(true, std::memory_order_release);
		}
	}

	if (dbOk) {
		s.filterRulesChangedStream.fire({});
		s.bookmarksChangedStream.fire({});
	}
}

// ---------------------------------------------------------------------------
// Settings toggles & selectors
// ---------------------------------------------------------------------------

bool PowerTools::localPremiumBadge() {
	return readSetting<bool>(QStringLiteral("Power.LocalPremiumBadge"), false);
}

void PowerTools::setLocalPremiumBadge(bool value) {
	writeSetting<bool>(QStringLiteral("Power.LocalPremiumBadge"), value);
}

bool PowerTools::topCenterNotifications() {
	return readSetting<bool>(QStringLiteral("Power.TopCenterNotifications"), false);
}

void PowerTools::setTopCenterNotifications(bool value) {
	writeSetting<bool>(QStringLiteral("Power.TopCenterNotifications"), value);
}

bool PowerTools::hideDrawerMyProfile() {
	return readSetting<bool>(QStringLiteral("Power.HideDrawer.MyProfile"), false);
}

void PowerTools::setHideDrawerMyProfile(bool value) {
	writeSetting<bool>(
		QStringLiteral("Power.HideDrawer.MyProfile"),
		value,
		QStringLiteral("Power.HideDrawerMyProfile"));
}

bool PowerTools::hideDrawerNewGroup() {
	return readSetting<bool>(QStringLiteral("Power.HideDrawer.NewGroup"), false);
}

void PowerTools::setHideDrawerNewGroup(bool value) {
	writeSetting<bool>(
		QStringLiteral("Power.HideDrawer.NewGroup"),
		value,
		QStringLiteral("Power.HideDrawerNewGroup"));
}

bool PowerTools::hideDrawerNewChannel() {
	return readSetting<bool>(QStringLiteral("Power.HideDrawer.NewChannel"), false);
}

void PowerTools::setHideDrawerNewChannel(bool value) {
	writeSetting<bool>(
		QStringLiteral("Power.HideDrawer.NewChannel"),
		value,
		QStringLiteral("Power.HideDrawerNewChannel"));
}

bool PowerTools::hideDrawerContacts() {
	return readSetting<bool>(QStringLiteral("Power.HideDrawer.Contacts"), false);
}

void PowerTools::setHideDrawerContacts(bool value) {
	writeSetting<bool>(
		QStringLiteral("Power.HideDrawer.Contacts"),
		value,
		QStringLiteral("Power.HideDrawerContacts"));
}

bool PowerTools::hideDrawerCalls() {
	return readSetting<bool>(QStringLiteral("Power.HideDrawer.Calls"), false);
}

void PowerTools::setHideDrawerCalls(bool value) {
	writeSetting<bool>(
		QStringLiteral("Power.HideDrawer.Calls"),
		value,
		QStringLiteral("Power.HideDrawerCalls"));
}

bool PowerTools::hideDrawerSavedMessages() {
	return readSetting<bool>(QStringLiteral("Power.HideDrawer.SavedMessages"), false);
}

void PowerTools::setHideDrawerSavedMessages(bool value) {
	writeSetting<bool>(
		QStringLiteral("Power.HideDrawer.SavedMessages"),
		value,
		QStringLiteral("Power.HideDrawerSavedMessages"));
}

bool PowerTools::hideDrawerNightMode() {
	return readSetting<bool>(QStringLiteral("Power.HideDrawer.NightMode"), false);
}

void PowerTools::setHideDrawerNightMode(bool value) {
	writeSetting<bool>(
		QStringLiteral("Power.HideDrawer.NightMode"),
		value,
		QStringLiteral("Power.HideDrawerNightMode"));
}

bool PowerTools::allowLocalCopyInProtectedChats() {
	return readSetting<bool>(QStringLiteral("Power.AllowLocalCopyProtected"), true);
}

void PowerTools::setAllowLocalCopyInProtectedChats(bool value) {
	writeSetting<bool>(
		QStringLiteral("Power.AllowLocalCopyProtected"),
		value,
		QStringLiteral("Power.AllowLocalCopyInProtectedChats"));
}

bool PowerTools::expandedAccountLimit() {
	return readSetting<bool>(QStringLiteral("Power.ExpandedAccountLimit"), true);
}

void PowerTools::setExpandedAccountLimit(bool value) {
	writeSetting<bool>(QStringLiteral("Power.ExpandedAccountLimit"), value);
}

DoubleClickAction PowerTools::doubleClickAction() {
	const auto raw = readSetting<int>(
		QStringLiteral("Power.DoubleClickAction"),
		static_cast<int>(DoubleClickAction::UpstreamDefault));
	const auto clamped = std::clamp(
		raw,
		static_cast<int>(DoubleClickAction::UpstreamDefault),
		static_cast<int>(DoubleClickAction::Disabled));
	return static_cast<DoubleClickAction>(clamped);
}

void PowerTools::setDoubleClickAction(DoubleClickAction value) {
	const auto clamped = std::clamp(
		static_cast<int>(value),
		static_cast<int>(DoubleClickAction::UpstreamDefault),
		static_cast<int>(DoubleClickAction::Disabled));
	writeSetting<int>(QStringLiteral("Power.DoubleClickAction"), clamped);
}

bool PowerTools::shadowbanEnabled() {
	return isShadowbanFeatureEnabled();
}

void PowerTools::setShadowbanEnabled(bool value) {
	state().shadowbanEnabledCache.store(value ? 1 : 0, std::memory_order_release);
	writeSetting<bool>(QStringLiteral("Power.ShadowbanEnabled"), value);
	notifyFilterRulesChanged();
}

bool PowerTools::spamFilterEnabled() {
	return isSpamFilterFeatureEnabled();
}

void PowerTools::setSpamFilterEnabled(bool value) {
	state().spamFilterEnabledCache.store(value ? 1 : 0, std::memory_order_release);
	writeSetting<bool>(QStringLiteral("Power.SpamFilterEnabled"), value);
	notifyFilterRulesChanged();
}

// ---------------------------------------------------------------------------
// Local Shadowban & Regex/Keyword Spam Filters (#20, #28)
// ---------------------------------------------------------------------------

bool PowerTools::isPeerShadowbanned(AccountId accountId, PeerId peerId) {
	if (!accountId || !peerId || !isShadowbanFeatureEnabled()) {
		return false;
	}
	auto &s = state();
	const std::lock_guard lock(s.cacheMutex);
	return s.shadowbans.find(PeerKey{ accountId, peerId }) != s.shadowbans.end();
}

void PowerTools::setPeerShadowbanned(
		AccountId accountId,
		PeerId peerId,
		bool banned,
		const QString &label) {
	if (!accountId || !peerId) {
		return;
	}
	auto &s = state();
	{
		const std::lock_guard opLock(s.opMutex);
		const auto createdAt = nowUnix();
		if (Database::instance().isOpen()) {
			(void)Database::instance().withHandle<bool>([&](sqlite3 *db) {
				if (!db || !ensureTables(db)) {
					return false;
				}
				if (banned) {
					Statement stmt(db,
						"INSERT INTO spark_shadowbans(account_id, peer_id, label, created_at) "
						"VALUES(?,?,?,?) "
						"ON CONFLICT(account_id, peer_id) DO UPDATE SET "
						"label = excluded.label;");
					return stmt.ok()
						&& stmt.bindInt(1, static_cast<std::int64_t>(accountId))
						&& stmt.bindInt(2, static_cast<std::int64_t>(peerId))
						&& stmt.bindText(3, label)
						&& stmt.bindInt(4, createdAt)
						&& stmt.stepDone();
				}
				Statement stmt(db,
					"DELETE FROM spark_shadowbans WHERE account_id = ? AND peer_id = ?;");
				return stmt.ok()
					&& stmt.bindInt(1, static_cast<std::int64_t>(accountId))
					&& stmt.bindInt(2, static_cast<std::int64_t>(peerId))
					&& stmt.stepDone();
			});
		}

		const std::lock_guard cacheLock(s.cacheMutex);
		const PeerKey key{ accountId, peerId };
		if (banned) {
			auto &entry = s.shadowbans[key];
			entry.accountId = accountId;
			entry.peerId = peerId;
			entry.label = label;
			if (entry.createdAt == 0) {
				entry.createdAt = createdAt;
			}
		} else {
			s.shadowbans.erase(key);
		}
	}
	notifyFilterRulesChanged();
}

std::vector<ShadowbanEntry> PowerTools::shadowbannedPeers(AccountId accountId) {
	auto &s = state();
	std::vector<ShadowbanEntry> result;
	{
		const std::lock_guard lock(s.cacheMutex);
		result.reserve(s.shadowbans.size());
		for (const auto &[key, entry] : s.shadowbans) {
			if (accountId == 0 || entry.accountId == accountId) {
				result.push_back(entry);
			}
		}
	}
	std::sort(result.begin(), result.end(), [](const auto &a, const auto &b) {
		return a.createdAt > b.createdAt;
	});
	return result;
}

bool PowerTools::matchesSpamFilter(const QString &text) {
	if (text.isEmpty() || !isSpamFilterFeatureEnabled()) {
		return false;
	}
	auto &s = state();
	const std::lock_guard lock(s.cacheMutex);
	for (const auto &entry : s.spamFilters) {
		if (!entry.rule.enabled || entry.rule.pattern.isEmpty()) {
			continue;
		}
		if (entry.rule.isRegex) {
			if (entry.regex.isValid() && entry.regex.match(text).hasMatch()) {
				return true;
			}
		} else {
			if (text.contains(entry.rule.pattern, Qt::CaseInsensitive)) {
				return true;
			}
		}
	}
	return false;
}

std::vector<SpamFilterRule> PowerTools::spamFilters() {
	auto &s = state();
	const std::lock_guard lock(s.cacheMutex);
	std::vector<SpamFilterRule> result;
	result.reserve(s.spamFilters.size());
	for (const auto &entry : s.spamFilters) {
		result.push_back(entry.rule);
	}
	return result;
}

bool PowerTools::addSpamFilter(
		const QString &pattern,
		bool isRegex,
		QString *errorOut) {
	if (pattern.trimmed().isEmpty()) {
		if (errorOut) {
			*errorOut = QStringLiteral("Pattern cannot be empty.");
		}
		return false;
	}
	QRegularExpression compiled;
	if (isRegex) {
		compiled = compileSpamRegex(pattern);
		if (!compiled.isValid()) {
			if (errorOut) {
				*errorOut = compiled.errorString();
			}
			return false;
		}
	}

	auto &s = state();
	{
		const std::lock_guard opLock(s.opMutex);
		{
			const std::lock_guard cacheLock(s.cacheMutex);
			for (const auto &existing : s.spamFilters) {
				if (existing.rule.isRegex == isRegex
					&& existing.rule.pattern == pattern) {
					if (errorOut) {
						*errorOut = QStringLiteral("Spam filter rule already exists.");
					}
					return false;
				}
			}
		}

		std::int64_t newId = 0;
		if (Database::instance().isOpen()) {
			const auto inserted = Database::instance().withHandle<std::int64_t>(
				[&](sqlite3 *db) -> std::int64_t {
					if (!db || !ensureTables(db)) {
						return 0;
					}
					Statement stmt(db,
						"INSERT INTO spark_spam_filters(pattern, is_regex, enabled) "
						"VALUES(?,?,1);");
					if (!stmt.ok()
						|| !stmt.bindText(1, pattern)
						|| !stmt.bindBool(2, isRegex)
						|| !stmt.stepDone()) {
						return 0;
					}
					return static_cast<std::int64_t>(sqlite3_last_insert_rowid(db));
				});
			if (inserted == 0) {
				if (errorOut) {
					*errorOut = QStringLiteral("Failed to save spam filter rule.");
				}
				return false;
			}
			newId = inserted;
		}

		{
			const std::lock_guard cacheLock(s.cacheMutex);
			if (newId == 0) {
				newId = nextFallbackIdLocked(s);
			}
			CompiledSpamRule item;
			item.rule.id = newId;
			item.rule.pattern = pattern;
			item.rule.isRegex = isRegex;
			item.rule.enabled = true;
			item.regex = std::move(compiled);
			s.spamFilters.push_back(std::move(item));
		}
	}
	notifyFilterRulesChanged();
	return true;
}

void PowerTools::removeSpamFilter(std::int64_t id) {
	auto &s = state();
	auto changed = false;
	{
		const std::lock_guard opLock(s.opMutex);
		if (id > 0 && Database::instance().isOpen()) {
			(void)Database::instance().withHandle<bool>([&](sqlite3 *db) {
				if (!db || !ensureTables(db)) {
					return false;
				}
				Statement stmt(db, "DELETE FROM spark_spam_filters WHERE id = ?;");
				return stmt.ok() && stmt.bindInt(1, id) && stmt.stepDone();
			});
		}

		const std::lock_guard cacheLock(s.cacheMutex);
		const auto it = std::remove_if(
			s.spamFilters.begin(),
			s.spamFilters.end(),
			[id](const CompiledSpamRule &item) {
				return item.rule.id == id;
			});
		if (it != s.spamFilters.end()) {
			s.spamFilters.erase(it, s.spamFilters.end());
			changed = true;
		}
	}
	if (changed) {
		notifyFilterRulesChanged();
	}
}

void PowerTools::setSpamFilterRuleEnabled(std::int64_t id, bool enabled) {
	auto &s = state();
	auto changed = false;
	{
		const std::lock_guard opLock(s.opMutex);
		if (id > 0 && Database::instance().isOpen()) {
			(void)Database::instance().withHandle<bool>([&](sqlite3 *db) {
				if (!db || !ensureTables(db)) {
					return false;
				}
				Statement stmt(db,
					"UPDATE spark_spam_filters SET enabled = ? WHERE id = ?;");
				return stmt.ok()
					&& stmt.bindBool(1, enabled)
					&& stmt.bindInt(2, id)
					&& stmt.stepDone();
			});
		}

		const std::lock_guard cacheLock(s.cacheMutex);
		for (auto &item : s.spamFilters) {
			if (item.rule.id == id) {
				if (item.rule.enabled != enabled) {
					item.rule.enabled = enabled;
					changed = true;
				}
				break;
			}
		}
	}
	if (changed) {
		notifyFilterRulesChanged();
	}
}

rpl::producer<> PowerTools::filterRulesChanged() {
	return state().filterRulesChangedStream.events();
}

void PowerTools::notifyFilterRulesChanged() {
	state().filterRulesChangedStream.fire({});
}

// ---------------------------------------------------------------------------
// Private Local Message Bookmarks (#47)
// ---------------------------------------------------------------------------

bool PowerTools::isBookmarked(
		AccountId accountId,
		PeerId peerId,
		MsgId msgId) {
	if (!accountId || !peerId || !msgId) {
		return false;
	}
	auto &s = state();
	const std::lock_guard lock(s.cacheMutex);
	return s.bookmarks.find(PeerMsgKey{ accountId, peerId, msgId })
		!= s.bookmarks.end();
}

bool PowerTools::toggleBookmark(const BookmarkEntry &entry) {
	if (!entry.accountId || !entry.peerId || !entry.msgId) {
		return false;
	}
	auto &s = state();
	bool nowBookmarked = false;
	{
		const std::lock_guard opLock(s.opMutex);
		const PeerMsgKey key{ entry.accountId, entry.peerId, entry.msgId };
		bool exists = false;
		{
			const std::lock_guard cacheLock(s.cacheMutex);
			exists = (s.bookmarks.find(key) != s.bookmarks.end());
		}

		if (exists) {
			if (Database::instance().isOpen()) {
				(void)Database::instance().withHandle<bool>([&](sqlite3 *db) {
					if (!db || !ensureTables(db)) {
						return false;
					}
					Statement stmt(db,
						"DELETE FROM spark_bookmarks "
						"WHERE account_id = ? AND peer_id = ? AND msg_id = ?;");
					return stmt.ok()
						&& stmt.bindInt(1, static_cast<std::int64_t>(entry.accountId))
						&& stmt.bindInt(2, static_cast<std::int64_t>(entry.peerId))
						&& stmt.bindInt(3, static_cast<std::int64_t>(entry.msgId))
						&& stmt.stepDone();
				});
			}
			const std::lock_guard cacheLock(s.cacheMutex);
			s.bookmarks.erase(key);
			nowBookmarked = false;
		} else {
			auto stored = entry;
			if (stored.createdAt <= 0) {
				stored.createdAt = nowUnix();
			}
			std::int64_t newId = 0;
			if (Database::instance().isOpen()) {
				newId = Database::instance().withHandle<std::int64_t>(
					[&](sqlite3 *db) -> std::int64_t {
						if (!db || !ensureTables(db)) {
							return 0;
						}
						Statement stmt(db,
							"INSERT INTO spark_bookmarks("
							"account_id, peer_id, msg_id, sender_name, peer_name, "
							"text_preview, msg_date, created_at) "
							"VALUES(?,?,?,?,?,?,?,?) "
							"ON CONFLICT(account_id, peer_id, msg_id) DO UPDATE SET "
							"sender_name = excluded.sender_name, "
							"peer_name = excluded.peer_name, "
							"text_preview = excluded.text_preview, "
							"msg_date = excluded.msg_date;");
						if (!stmt.ok()
							|| !stmt.bindInt(1, static_cast<std::int64_t>(stored.accountId))
							|| !stmt.bindInt(2, static_cast<std::int64_t>(stored.peerId))
							|| !stmt.bindInt(3, static_cast<std::int64_t>(stored.msgId))
							|| !stmt.bindText(4, stored.senderName)
							|| !stmt.bindText(5, stored.peerName)
							|| !stmt.bindText(6, stored.textPreview)
							|| !stmt.bindInt(7, stored.msgDate)
							|| !stmt.bindInt(8, stored.createdAt)
							|| !stmt.stepDone()) {
							return 0;
						}
						return static_cast<std::int64_t>(sqlite3_last_insert_rowid(db));
					});
			}
			const std::lock_guard cacheLock(s.cacheMutex);
			stored.id = (newId != 0) ? newId : nextFallbackIdLocked(s);
			s.bookmarks.emplace(key, std::move(stored));
			nowBookmarked = true;
		}
	}
	s.bookmarksChangedStream.fire({});
	return nowBookmarked;
}

void PowerTools::removeBookmark(
		AccountId accountId,
		PeerId peerId,
		MsgId msgId) {
	if (!accountId || !peerId || !msgId) {
		return;
	}
	auto &s = state();
	auto changed = false;
	{
		const std::lock_guard opLock(s.opMutex);
		if (Database::instance().isOpen()) {
			(void)Database::instance().withHandle<bool>([&](sqlite3 *db) {
				if (!db || !ensureTables(db)) {
					return false;
				}
				Statement stmt(db,
					"DELETE FROM spark_bookmarks "
					"WHERE account_id = ? AND peer_id = ? AND msg_id = ?;");
				return stmt.ok()
					&& stmt.bindInt(1, static_cast<std::int64_t>(accountId))
					&& stmt.bindInt(2, static_cast<std::int64_t>(peerId))
					&& stmt.bindInt(3, static_cast<std::int64_t>(msgId))
					&& stmt.stepDone();
			});
		}

		const std::lock_guard cacheLock(s.cacheMutex);
		changed = (s.bookmarks.erase(PeerMsgKey{ accountId, peerId, msgId }) > 0);
	}
	if (changed) {
		s.bookmarksChangedStream.fire({});
	}
}

std::vector<BookmarkEntry> PowerTools::bookmarks(
		AccountId accountId,
		const QString &query) {
	auto &s = state();
	const auto needle = query.trimmed();
	std::vector<BookmarkEntry> result;
	{
		const std::lock_guard lock(s.cacheMutex);
		result.reserve(s.bookmarks.size());
		for (const auto &[key, entry] : s.bookmarks) {
			if (accountId != 0 && entry.accountId != accountId) {
				continue;
			}
			if (!needle.isEmpty()
				&& !entry.textPreview.contains(needle, Qt::CaseInsensitive)
				&& !entry.senderName.contains(needle, Qt::CaseInsensitive)
				&& !entry.peerName.contains(needle, Qt::CaseInsensitive)) {
				continue;
			}
			result.push_back(entry);
		}
	}
	std::sort(result.begin(), result.end(), [](const auto &a, const auto &b) {
		if (a.createdAt != b.createdAt) {
			return a.createdAt > b.createdAt;
		}
		return a.id > b.id;
	});
	return result;
}

rpl::producer<> PowerTools::bookmarksChanged() {
	return state().bookmarksChangedStream.events();
}

// ---------------------------------------------------------------------------
// Private Per-Chat Sticky Notes (#44)
// ---------------------------------------------------------------------------

bool PowerTools::hasPeerNote(AccountId accountId, PeerId peerId) {
	if (!accountId || !peerId) {
		return false;
	}
	auto &s = state();
	const std::lock_guard lock(s.cacheMutex);
	return s.peerNotes.find(PeerKey{ accountId, peerId }) != s.peerNotes.end();
}

QString PowerTools::peerNote(AccountId accountId, PeerId peerId) {
	if (!accountId || !peerId) {
		return QString();
	}
	auto &s = state();
	const std::lock_guard lock(s.cacheMutex);
	const auto it = s.peerNotes.find(PeerKey{ accountId, peerId });
	return (it != s.peerNotes.end()) ? it->second : QString();
}

void PowerTools::setPeerNote(
		AccountId accountId,
		PeerId peerId,
		const QString &note) {
	if (!accountId || !peerId) {
		return;
	}
	auto &s = state();
	const auto isEmpty = note.trimmed().isEmpty();
	const std::lock_guard opLock(s.opMutex);
	if (Database::instance().isOpen()) {
		(void)Database::instance().withHandle<bool>([&](sqlite3 *db) {
			if (!db || !ensureTables(db)) {
				return false;
			}
			if (isEmpty) {
				Statement stmt(db,
					"DELETE FROM spark_peer_notes WHERE account_id = ? AND peer_id = ?;");
				return stmt.ok()
					&& stmt.bindInt(1, static_cast<std::int64_t>(accountId))
					&& stmt.bindInt(2, static_cast<std::int64_t>(peerId))
					&& stmt.stepDone();
			}
			Statement stmt(db,
				"INSERT INTO spark_peer_notes(account_id, peer_id, note, updated_at) "
				"VALUES(?,?,?,?) "
				"ON CONFLICT(account_id, peer_id) DO UPDATE SET "
				"note = excluded.note, updated_at = excluded.updated_at;");
			return stmt.ok()
				&& stmt.bindInt(1, static_cast<std::int64_t>(accountId))
				&& stmt.bindInt(2, static_cast<std::int64_t>(peerId))
				&& stmt.bindText(3, note)
				&& stmt.bindInt(4, nowUnix())
				&& stmt.stepDone();
		});
	}

	const std::lock_guard cacheLock(s.cacheMutex);
	const PeerKey key{ accountId, peerId };
	if (isEmpty) {
		s.peerNotes.erase(key);
	} else {
		s.peerNotes[key] = note;
	}
}

// ---------------------------------------------------------------------------
// Local Remind-Me Message Timers (#41)
// ---------------------------------------------------------------------------

std::int64_t PowerTools::addReminder(const ReminderEntry &entry) {
	if (!entry.accountId || !entry.peerId) {
		return 0;
	}
	auto &s = state();
	const std::lock_guard opLock(s.opMutex);
	auto stored = entry;
	stored.fired = false;

	std::int64_t newId = 0;
	if (Database::instance().isOpen()) {
		newId = Database::instance().withHandle<std::int64_t>(
			[&](sqlite3 *db) -> std::int64_t {
				if (!db || !ensureTables(db)) {
					return 0;
				}
				Statement stmt(db,
					"INSERT INTO spark_reminders("
					"account_id, peer_id, msg_id, peer_name, preview_text, remind_at, fired) "
					"VALUES(?,?,?,?,?,?,0);");
				if (!stmt.ok()
					|| !stmt.bindInt(1, static_cast<std::int64_t>(stored.accountId))
					|| !stmt.bindInt(2, static_cast<std::int64_t>(stored.peerId))
					|| !stmt.bindInt(3, static_cast<std::int64_t>(stored.msgId))
					|| !stmt.bindText(4, stored.peerName)
					|| !stmt.bindText(5, stored.previewText)
					|| !stmt.bindInt(6, stored.remindAt)
					|| !stmt.stepDone()) {
					return 0;
				}
				return static_cast<std::int64_t>(sqlite3_last_insert_rowid(db));
			});
	}

	const std::lock_guard cacheLock(s.cacheMutex);
	stored.id = (newId != 0) ? newId : nextFallbackIdLocked(s);
	const auto id = stored.id;
	s.reminders.push_back(std::move(stored));
	recomputeNextReminderLocked(s);
	return id;
}

bool PowerTools::hasDueReminders(std::int64_t nowUnix) {
	const auto next = state().nextReminderUnix.load(std::memory_order_acquire);
	return next != kNoReminderDue && next <= nowUnix;
}

std::vector<ReminderEntry> PowerTools::popDueReminders(std::int64_t nowUnix) {
	auto &s = state();
	std::vector<ReminderEntry> due;
	const std::lock_guard opLock(s.opMutex);
	{
		const std::lock_guard cacheLock(s.cacheMutex);
		std::vector<ReminderEntry> remaining;
		remaining.reserve(s.reminders.size());
		for (auto &entry : s.reminders) {
			if (!entry.fired && entry.remindAt <= nowUnix) {
				entry.fired = true;
				due.push_back(entry);
			} else if (!entry.fired) {
				remaining.push_back(std::move(entry));
			}
		}
		s.reminders = std::move(remaining);
		recomputeNextReminderLocked(s);
	}

	if (!due.empty() && Database::instance().isOpen()) {
		(void)Database::instance().withHandle<bool>([&](sqlite3 *db) {
			if (!db || !ensureTables(db)) {
				return false;
			}
			if (!Database::beginImmediate(db)) {
				return false;
			}
			for (const auto &entry : due) {
				if (entry.id <= 0) {
					continue;
				}
				Statement stmt(db,
					"UPDATE spark_reminders SET fired = 1 WHERE id = ?;");
				if (!stmt.ok() || !stmt.bindInt(1, entry.id) || !stmt.stepDone()) {
					(void)Database::rollback(db);
					return false;
				}
			}
			return Database::commit(db);
		});
	}

	std::sort(due.begin(), due.end(), [](const auto &a, const auto &b) {
		return a.remindAt < b.remindAt;
	});
	return due;
}

std::vector<ReminderEntry> PowerTools::pendingReminders(AccountId accountId) {
	auto &s = state();
	std::vector<ReminderEntry> result;
	{
		const std::lock_guard lock(s.cacheMutex);
		result.reserve(s.reminders.size());
		for (const auto &entry : s.reminders) {
			if (!entry.fired && (accountId == 0 || entry.accountId == accountId)) {
				result.push_back(entry);
			}
		}
	}
	std::sort(result.begin(), result.end(), [](const auto &a, const auto &b) {
		return a.remindAt < b.remindAt;
	});
	return result;
}

void PowerTools::removeReminder(std::int64_t id) {
	auto &s = state();
	const std::lock_guard opLock(s.opMutex);
	if (id > 0 && Database::instance().isOpen()) {
		(void)Database::instance().withHandle<bool>([&](sqlite3 *db) {
			if (!db || !ensureTables(db)) {
				return false;
			}
			Statement stmt(db, "DELETE FROM spark_reminders WHERE id = ?;");
			return stmt.ok() && stmt.bindInt(1, id) && stmt.stepDone();
		});
	}

	const std::lock_guard cacheLock(s.cacheMutex);
	const auto it = std::remove_if(
		s.reminders.begin(),
		s.reminders.end(),
		[id](const ReminderEntry &entry) { return entry.id == id; });
	if (it != s.reminders.end()) {
		s.reminders.erase(it, s.reminders.end());
		recomputeNextReminderLocked(s);
	}
}

// ---------------------------------------------------------------------------
// Persistent Outbound Activity (#36, runtime-only opt-in)
// ---------------------------------------------------------------------------

PersistentActivityMode PowerTools::persistentActivity(
		AccountId accountId,
		PeerId peerId) {
	if (!accountId || !peerId) {
		return PersistentActivityMode::Off;
	}
	auto &s = state();
	const std::lock_guard lock(s.cacheMutex);
	const auto it = s.persistentActivities.find(PeerKey{ accountId, peerId });
	return (it != s.persistentActivities.end())
		? it->second
		: PersistentActivityMode::Off;
}

std::vector<std::tuple<AccountId, PeerId, PersistentActivityMode>>
PowerTools::activePersistentActivities() {
	auto &s = state();
	const std::lock_guard lock(s.cacheMutex);
	std::vector<std::tuple<AccountId, PeerId, PersistentActivityMode>> result;
	result.reserve(s.persistentActivities.size());
	for (const auto &[key, mode] : s.persistentActivities) {
		if (mode != PersistentActivityMode::Off) {
			result.emplace_back(key.accountId, key.peerId, mode);
		}
	}
	return result;
}

void PowerTools::setPersistentActivity(
		AccountId accountId,
		PeerId peerId,
		PersistentActivityMode mode) {
	if (!accountId || !peerId) {
		return;
	}
	auto &s = state();
	const std::lock_guard lock(s.cacheMutex);
	const PeerKey key{ accountId, peerId };
	if (mode == PersistentActivityMode::Off) {
		s.persistentActivities.erase(key);
	} else {
		s.persistentActivities[key] = mode;
	}
}

void PowerTools::clearPersistentActivitiesForAccount(AccountId accountId) {
	if (!accountId) {
		return;
	}
	auto &s = state();
	const std::lock_guard lock(s.cacheMutex);
	for (auto it = s.persistentActivities.begin(); it != s.persistentActivities.end(); ) {
		if (it->first.accountId == accountId) {
			it = s.persistentActivities.erase(it);
		} else {
			++it;
		}
	}
}

// ---------------------------------------------------------------------------
// Inline Math & Expression Evaluator (#37)
// ---------------------------------------------------------------------------

MathEvalResult PowerTools::evaluateMathExpression(const QString &expression) {
	auto trimmed = expression.trimmed();
	if (trimmed.startsWith(QLatin1Char('='))) {
		trimmed = trimmed.mid(1).trimmed();
	}
	MathParser parser(trimmed.toStdString());
	return parser.evaluate();
}

// ---------------------------------------------------------------------------
// Single-File Backup & Restore (#27)
// ---------------------------------------------------------------------------

QByteArray PowerTools::exportBackupJson(AccountId accountId) {
	SparkSettings::sync();

	QJsonObject root;
	root.insert(QStringLiteral("format"), QStringLiteral("spark-desktop-backup"));
	root.insert(QStringLiteral("version"), 1);
	root.insert(QStringLiteral("exportedAt"), static_cast<qint64>(nowUnix()));
	root.insert(QStringLiteral("accountId"), static_cast<qint64>(accountId));

	QJsonObject sparkObj;
	sparkObj.insert(QStringLiteral("saveSelfDeleted"), SparkSettings::saveSelfDeleted());
	sparkObj.insert(QStringLiteral("saveTtlExpiredMessages"), SparkSettings::saveTtlExpiredMessages());
	sparkObj.insert(QStringLiteral("deletedIndicator"), static_cast<int>(SparkSettings::deletedIndicator()));
	sparkObj.insert(QStringLiteral("deletedBubbleOpacity"), static_cast<double>(SparkSettings::deletedBubbleOpacity()));
	sparkObj.insert(QStringLiteral("ghostSubModes"), static_cast<qint64>(SparkSettings::ghostSubModes()));
	sparkObj.insert(QStringLiteral("sendReadOnOutgoing"), SparkSettings::sendReadOnOutgoing());
	sparkObj.insert(QStringLiteral("pluginsEnabled"), SparkSettings::pluginsEnabled());
	sparkObj.insert(QStringLiteral("aiTargetLanguage"), SparkSettings::aiTargetLanguage());
	sparkObj.insert(QStringLiteral("llmThreads"), SparkSettings::llmThreads());
	sparkObj.insert(QStringLiteral("embeddingThreads"), SparkSettings::embeddingThreads());
	sparkObj.insert(QStringLiteral("llmContextSize"), SparkSettings::llmContextSize());
	sparkObj.insert(QStringLiteral("useVulkan"), SparkSettings::useVulkan());
	sparkObj.insert(QStringLiteral("useDirectML"), SparkSettings::useDirectML());
	sparkObj.insert(QStringLiteral("useCoreML"), SparkSettings::useCoreML());
	sparkObj.insert(QStringLiteral("semanticSearchEnabled"), SparkSettings::semanticSearchEnabled());
	sparkObj.insert(QStringLiteral("voiceTranscriptionEnabled"), SparkSettings::voiceTranscriptionEnabled());
	sparkObj.insert(QStringLiteral("sanitizeUrls"), SparkSettings::sanitizeUrls());
	sparkObj.insert(QStringLiteral("stripZeroWidthWatermarks"), SparkSettings::stripZeroWidthWatermarks());
	sparkObj.insert(QStringLiteral("encryptedArchive"), SparkSettings::encryptedArchive());
	sparkObj.insert(QStringLiteral("streamerMode"), SparkSettings::streamerMode());
	sparkObj.insert(QStringLiteral("bubbleCornerRadius"), SparkSettings::bubbleCornerRadius());
	sparkObj.insert(QStringLiteral("hideStoriesShelf"), SparkSettings::hideStoriesShelf());
	sparkObj.insert(QStringLiteral("hideFolderUnreadBadges"), SparkSettings::hideFolderUnreadBadges());
	sparkObj.insert(QStringLiteral("hideAllChatsTab"), SparkSettings::hideAllChatsTab());
	sparkObj.insert(QStringLiteral("hideSponsoredMessages"), SparkSettings::hideSponsoredMessages());
	sparkObj.insert(QStringLiteral("hideSimilarChannels"), SparkSettings::hideSimilarChannels());
	sparkObj.insert(QStringLiteral("hideMessageReactions"), SparkSettings::hideMessageReactions());
	sparkObj.insert(QStringLiteral("centerChatTitle"), SparkSettings::centerChatTitle());
	sparkObj.insert(QStringLiteral("sendMediaUncompressedByDefault"), SparkSettings::sendMediaUncompressedByDefault());
	sparkObj.insert(QStringLiteral("confirmStickerGifSend"), SparkSettings::confirmStickerGifSend());
	sparkObj.insert(QStringLiteral("showProfilePeerIdAndDc"), SparkSettings::showProfilePeerIdAndDc());
	root.insert(QStringLiteral("sparkSettings"), sparkObj);

	QJsonArray ghostOverridesArr;
	{
		auto &ss = settingsStore();
		const std::lock_guard lock(ss.mutex);
		ss.store.sync();
		const auto size = ss.store.beginReadArray(QStringLiteral("GhostPeerOverrides"));
		for (int i = 0; i < size; ++i) {
			ss.store.setArrayIndex(i);
			const auto peer = ss.store.value(QStringLiteral("peerId")).toLongLong();
			const auto mask = ss.store.value(QStringLiteral("mask"), 0).toLongLong();
			if (peer != 0) {
				QJsonObject item;
				item.insert(QStringLiteral("peerId"), static_cast<qint64>(peer));
				item.insert(QStringLiteral("mask"), static_cast<qint64>(mask));
				ghostOverridesArr.append(item);
			}
		}
		ss.store.endArray();
	}
	root.insert(QStringLiteral("ghostPeerOverrides"), ghostOverridesArr);

	QJsonObject powerObj;
	powerObj.insert(QStringLiteral("localPremiumBadge"), localPremiumBadge());
	powerObj.insert(QStringLiteral("topCenterNotifications"), topCenterNotifications());
	powerObj.insert(QStringLiteral("hideDrawerMyProfile"), hideDrawerMyProfile());
	powerObj.insert(QStringLiteral("hideDrawerNewGroup"), hideDrawerNewGroup());
	powerObj.insert(QStringLiteral("hideDrawerNewChannel"), hideDrawerNewChannel());
	powerObj.insert(QStringLiteral("hideDrawerContacts"), hideDrawerContacts());
	powerObj.insert(QStringLiteral("hideDrawerCalls"), hideDrawerCalls());
	powerObj.insert(QStringLiteral("hideDrawerSavedMessages"), hideDrawerSavedMessages());
	powerObj.insert(QStringLiteral("hideDrawerNightMode"), hideDrawerNightMode());
	powerObj.insert(QStringLiteral("allowLocalCopyInProtectedChats"), allowLocalCopyInProtectedChats());
	powerObj.insert(QStringLiteral("expandedAccountLimit"), expandedAccountLimit());
	powerObj.insert(QStringLiteral("doubleClickAction"), static_cast<int>(doubleClickAction()));
	powerObj.insert(QStringLiteral("shadowbanEnabled"), shadowbanEnabled());
	powerObj.insert(QStringLiteral("spamFilterEnabled"), spamFilterEnabled());
	root.insert(QStringLiteral("powerSettings"), powerObj);

	QJsonArray shadowbanArr;
	QJsonArray filterArr;
	QJsonArray bookmarkArr;
	QJsonArray noteArr;
	QJsonArray reminderArr;
	{
		auto &s = state();
		const std::lock_guard lock(s.cacheMutex);
		for (const auto &[key, entry] : s.shadowbans) {
			if (accountId != 0 && entry.accountId != accountId) {
				continue;
			}
			QJsonObject obj;
			obj.insert(QStringLiteral("accountId"), static_cast<qint64>(entry.accountId));
			obj.insert(QStringLiteral("peerId"), static_cast<qint64>(entry.peerId));
			obj.insert(QStringLiteral("label"), entry.label);
			obj.insert(QStringLiteral("createdAt"), static_cast<qint64>(entry.createdAt));
			shadowbanArr.append(obj);
		}
		for (const auto &entry : s.spamFilters) {
			QJsonObject obj;
			obj.insert(QStringLiteral("pattern"), entry.rule.pattern);
			obj.insert(QStringLiteral("isRegex"), entry.rule.isRegex);
			obj.insert(QStringLiteral("enabled"), entry.rule.enabled);
			filterArr.append(obj);
		}
		for (const auto &[key, entry] : s.bookmarks) {
			if (accountId != 0 && entry.accountId != accountId) {
				continue;
			}
			QJsonObject obj;
			obj.insert(QStringLiteral("accountId"), static_cast<qint64>(entry.accountId));
			obj.insert(QStringLiteral("peerId"), static_cast<qint64>(entry.peerId));
			obj.insert(QStringLiteral("msgId"), static_cast<qint64>(entry.msgId));
			obj.insert(QStringLiteral("senderName"), entry.senderName);
			obj.insert(QStringLiteral("peerName"), entry.peerName);
			obj.insert(QStringLiteral("textPreview"), entry.textPreview);
			obj.insert(QStringLiteral("msgDate"), static_cast<qint64>(entry.msgDate));
			obj.insert(QStringLiteral("createdAt"), static_cast<qint64>(entry.createdAt));
			bookmarkArr.append(obj);
		}
		for (const auto &[key, note] : s.peerNotes) {
			if (accountId != 0 && key.accountId != accountId) {
				continue;
			}
			QJsonObject obj;
			obj.insert(QStringLiteral("accountId"), static_cast<qint64>(key.accountId));
			obj.insert(QStringLiteral("peerId"), static_cast<qint64>(key.peerId));
			obj.insert(QStringLiteral("note"), note);
			noteArr.append(obj);
		}
		for (const auto &entry : s.reminders) {
			if (entry.fired || (accountId != 0 && entry.accountId != accountId)) {
				continue;
			}
			QJsonObject obj;
			obj.insert(QStringLiteral("accountId"), static_cast<qint64>(entry.accountId));
			obj.insert(QStringLiteral("peerId"), static_cast<qint64>(entry.peerId));
			obj.insert(QStringLiteral("msgId"), static_cast<qint64>(entry.msgId));
			obj.insert(QStringLiteral("peerName"), entry.peerName);
			obj.insert(QStringLiteral("previewText"), entry.previewText);
			obj.insert(QStringLiteral("remindAt"), static_cast<qint64>(entry.remindAt));
			reminderArr.append(obj);
		}
	}

	root.insert(QStringLiteral("shadowbans"), shadowbanArr);
	root.insert(QStringLiteral("spamFilters"), filterArr);
	root.insert(QStringLiteral("bookmarks"), bookmarkArr);
	root.insert(QStringLiteral("peerNotes"), noteArr);
	root.insert(QStringLiteral("pendingReminders"), reminderArr);

	{
		QJsonObject radarObj;
		radarObj.insert(
			QStringLiteral("windowBackdropMaterial"),
			static_cast<int>(MediaRadar::windowBackdropMaterial()));
		radarObj.insert(
			QStringLiteral("customMonoFontFamily"),
			MediaRadar::customMonoFontFamily());
		radarObj.insert(
			QStringLiteral("downloadSpeedPreset"),
			static_cast<int>(MediaRadar::downloadSpeedPreset()));
		radarObj.insert(QStringLiteral("radarEnabled"), MediaRadar::radarEnabled());
		radarObj.insert(
			QStringLiteral("radarTrackMentions"),
			MediaRadar::radarTrackMentions());
		radarObj.insert(
			QStringLiteral("radarToastEnabled"),
			MediaRadar::radarToastEnabled());
		QJsonArray rulesArr;
		for (const auto &rule : MediaRadar::radarRules()) {
			QJsonObject rObj;
			rObj.insert(QStringLiteral("pattern"), rule.pattern);
			rObj.insert(QStringLiteral("isRegex"), rule.isRegex);
			rObj.insert(QStringLiteral("enabled"), rule.enabled);
			rulesArr.append(rObj);
		}
		radarObj.insert(QStringLiteral("rules"), rulesArr);
		root.insert(QStringLiteral("mediaRadar"), radarObj);
	}

	{
		ThemeStudio::ensureInitialized();
		QJsonObject themeObj;
		themeObj.insert(
			QStringLiteral("customColorsEnabled"),
			ThemeStudio::customColorsEnabled());
		themeObj.insert(
			QStringLiteral("wallpaperEnabled"),
			ThemeStudio::wallpaperEnabled());
		themeObj.insert(
			QStringLiteral("wallpaperPath"),
			ThemeStudio::wallpaperPath());
		themeObj.insert(
			QStringLiteral("wallpaperDimPercent"),
			ThemeStudio::wallpaperDimPercent());
		themeObj.insert(
			QStringLiteral("wallpaperBlurRadius"),
			ThemeStudio::wallpaperBlurRadius());
		themeObj.insert(
			QStringLiteral("surfaceGlassOpacityPercent"),
			ThemeStudio::surfaceGlassOpacityPercent());
		themeObj.insert(
			QStringLiteral("sidebarGlassOpacityPercent"),
			ThemeStudio::sidebarGlassOpacityPercent());
		themeObj.insert(
			QStringLiteral("headerGlassOpacityPercent"),
			ThemeStudio::headerGlassOpacityPercent());
		themeObj.insert(
			QStringLiteral("chatGlassOpacityPercent"),
			ThemeStudio::chatGlassOpacityPercent());
		QJsonObject colorsObj;
		constexpr UiElementColorRole kRoles[] = {
			UiElementColorRole::SidebarBg,
			UiElementColorRole::SidebarActiveBg,
			UiElementColorRole::HeaderBg,
			UiElementColorRole::ComposerBg,
			UiElementColorRole::IncomingBubbleBg,
			UiElementColorRole::OutgoingBubbleBg,
			UiElementColorRole::AccentColor,
			UiElementColorRole::PrimaryTextFg,
		};
		for (const auto role : kRoles) {
			if (const auto color = ThemeStudio::elementColor(role);
					color && color->isValid()) {
				colorsObj.insert(
					QString::number(static_cast<int>(role)),
					color->name(QColor::HexArgb));
			}
		}
		themeObj.insert(QStringLiteral("elementColors"), colorsObj);
		root.insert(QStringLiteral("themeStudio"), themeObj);
	}

	root.insert(
		QStringLiteral("nextGen"),
		NextGen::exportBackupState(accountId));

	if (accountId != 0) {
		const auto lp = LocalPremium::profile(accountId);
		QJsonObject lpObj;
		lpObj.insert(
			QStringLiteral("emojiStatusDocId"),
			static_cast<qint64>(lp.emojiStatusDocId));
		lpObj.insert(QStringLiteral("hasNameColor"), lp.hasNameColor);
		lpObj.insert(
			QStringLiteral("nameColorIndex"),
			static_cast<int>(lp.nameColorIndex));
		lpObj.insert(
			QStringLiteral("nameBgEmojiId"),
			static_cast<qint64>(lp.nameBgEmojiId));
		lpObj.insert(QStringLiteral("hasProfileColor"), lp.hasProfileColor);
		lpObj.insert(
			QStringLiteral("profileColorIndex"),
			static_cast<int>(lp.profileColorIndex));
		lpObj.insert(
			QStringLiteral("profileBgEmojiId"),
			static_cast<qint64>(lp.profileBgEmojiId));
		root.insert(QStringLiteral("localPremium"), lpObj);
	}

	return QJsonDocument(root).toJson(QJsonDocument::Indented);
}

bool PowerTools::importBackupJson(
		const QByteArray &jsonBytes,
		AccountId accountId,
		QString *summaryOrError) {
	QJsonParseError parseError;
	const auto doc = QJsonDocument::fromJson(jsonBytes, &parseError);
	if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
		if (summaryOrError) {
			*summaryOrError = Spark::Tr(
				"Invalid JSON backup: %1.",
				"Некорректный JSON резервной копии: %1.",
				"Ungültige JSON-Sicherung: %1.")
				.arg(parseError.errorString());
		}
		return false;
	}

	const auto root = doc.object();
	if (root.contains(QStringLiteral("format"))
		&& root.value(QStringLiteral("format")).toString()
			!= QStringLiteral("spark-desktop-backup")) {
		if (summaryOrError) {
			*summaryOrError = Spark::Tr(
				"Unsupported backup format.",
				"Неподдерживаемый формат резервной копии.",
				"Nicht unterstütztes Sicherungsformat.");
		}
		return false;
	}

	int sparkCount = 0;
	int overrideCount = 0;
	int powerCount = 0;
	int shadowbanCount = 0;
	int filterCount = 0;
	int bookmarkCount = 0;
	int noteCount = 0;
	int reminderCount = 0;
	int radarSettingCount = 0;
	int radarRuleCount = 0;
	int themeCount = 0;
	int nextGenCount = 0;
	int localPremiumCount = 0;

	if (const auto v = root.value(QStringLiteral("sparkSettings")); v.isObject()) {
		const auto o = v.toObject();
		const auto readBoolKey = [&](const QString &k, auto setter) {
			if (const auto val = o.value(k); val.isBool()) {
				setter(val.toBool());
				++sparkCount;
			}
		};
		const auto readIntKey = [&](const QString &k, auto setter) {
			if (const auto val = o.value(k); val.isDouble()) {
				setter(val.toInt());
				++sparkCount;
			}
		};

		readBoolKey(QStringLiteral("saveSelfDeleted"), SparkSettings::setSaveSelfDeleted);
		readBoolKey(QStringLiteral("saveTtlExpiredMessages"), SparkSettings::setSaveTtlExpiredMessages);
		if (const auto val = o.value(QStringLiteral("deletedIndicator")); val.isDouble()) {
			const auto raw = std::clamp(
				val.toInt(),
				static_cast<int>(DeletedIndicator::TrashBadge),
				static_cast<int>(DeletedIndicator::TrashBadgeAndDimmedBubble));
			SparkSettings::setDeletedIndicator(static_cast<DeletedIndicator>(raw));
			++sparkCount;
		}
		if (const auto val = o.value(QStringLiteral("deletedBubbleOpacity")); val.isDouble()) {
			SparkSettings::setDeletedBubbleOpacity(static_cast<qreal>(val.toDouble()));
			++sparkCount;
		}
		if (const auto val = o.value(QStringLiteral("ghostSubModes")); val.isDouble()) {
			SparkSettings::setGhostSubModes(
				static_cast<GhostSubModes>(val.toInteger()));
			++sparkCount;
		}
		readBoolKey(QStringLiteral("sendReadOnOutgoing"), SparkSettings::setSendReadOnOutgoing);
		readBoolKey(QStringLiteral("pluginsEnabled"), SparkSettings::setPluginsEnabled);
		if (const auto val = o.value(QStringLiteral("aiTargetLanguage")); val.isString()) {
			SparkSettings::setAiTargetLanguage(val.toString());
			++sparkCount;
		}
		readIntKey(QStringLiteral("llmThreads"), SparkSettings::setLlmThreads);
		readIntKey(QStringLiteral("embeddingThreads"), SparkSettings::setEmbeddingThreads);
		readIntKey(QStringLiteral("llmContextSize"), SparkSettings::setLlmContextSize);
		readBoolKey(QStringLiteral("useVulkan"), SparkSettings::setUseVulkan);
		readBoolKey(QStringLiteral("useDirectML"), SparkSettings::setUseDirectML);
		readBoolKey(QStringLiteral("useCoreML"), SparkSettings::setUseCoreML);
		readBoolKey(QStringLiteral("semanticSearchEnabled"), SparkSettings::setSemanticSearchEnabled);
		readBoolKey(QStringLiteral("voiceTranscriptionEnabled"), SparkSettings::setVoiceTranscriptionEnabled);
		readBoolKey(QStringLiteral("sanitizeUrls"), SparkSettings::setSanitizeUrls);
		readBoolKey(QStringLiteral("stripZeroWidthWatermarks"), SparkSettings::setStripZeroWidthWatermarks);
		readBoolKey(QStringLiteral("encryptedArchive"), SparkSettings::setEncryptedArchive);
		readBoolKey(QStringLiteral("streamerMode"), SparkSettings::setStreamerMode);
		readIntKey(QStringLiteral("bubbleCornerRadius"), SparkSettings::setBubbleCornerRadius);
		readBoolKey(QStringLiteral("hideStoriesShelf"), SparkSettings::setHideStoriesShelf);
		readBoolKey(QStringLiteral("hideFolderUnreadBadges"), SparkSettings::setHideFolderUnreadBadges);
		readBoolKey(QStringLiteral("hideAllChatsTab"), SparkSettings::setHideAllChatsTab);
		readBoolKey(QStringLiteral("hideSponsoredMessages"), SparkSettings::setHideSponsoredMessages);
		readBoolKey(QStringLiteral("hideSimilarChannels"), SparkSettings::setHideSimilarChannels);
		readBoolKey(QStringLiteral("hideMessageReactions"), SparkSettings::setHideMessageReactions);
		readBoolKey(QStringLiteral("centerChatTitle"), SparkSettings::setCenterChatTitle);
		readBoolKey(QStringLiteral("sendMediaUncompressedByDefault"), SparkSettings::setSendMediaUncompressedByDefault);
		readBoolKey(QStringLiteral("confirmStickerGifSend"), SparkSettings::setConfirmStickerGifSend);
		readBoolKey(QStringLiteral("showProfilePeerIdAndDc"), SparkSettings::setShowProfilePeerIdAndDc);
	}

	if (const auto v = root.value(QStringLiteral("ghostPeerOverrides")); v.isArray()) {
		for (const auto &item : v.toArray()) {
			if (!item.isObject()) {
				continue;
			}
			const auto o = item.toObject();
			const auto peerId = static_cast<PeerId>(
				o.value(QStringLiteral("peerId")).toInteger());
			const auto mask = static_cast<GhostSubModes>(
				o.value(QStringLiteral("mask")).toInteger());
			if (peerId != 0) {
				SparkSettings::setGhostPeerOverride(peerId, mask);
				++overrideCount;
			}
		}
		SparkSettings::sync();
	}

	if (const auto v = root.value(QStringLiteral("powerSettings")); v.isObject()) {
		const auto o = v.toObject();
		const auto readBoolKey = [&](const QString &k, auto setter) {
			if (const auto val = o.value(k); val.isBool()) {
				setter(val.toBool());
				++powerCount;
			}
		};
		readBoolKey(QStringLiteral("localPremiumBadge"), setLocalPremiumBadge);
		readBoolKey(QStringLiteral("topCenterNotifications"), setTopCenterNotifications);
		readBoolKey(QStringLiteral("hideDrawerMyProfile"), setHideDrawerMyProfile);
		readBoolKey(QStringLiteral("hideDrawerNewGroup"), setHideDrawerNewGroup);
		readBoolKey(QStringLiteral("hideDrawerNewChannel"), setHideDrawerNewChannel);
		readBoolKey(QStringLiteral("hideDrawerContacts"), setHideDrawerContacts);
		readBoolKey(QStringLiteral("hideDrawerCalls"), setHideDrawerCalls);
		readBoolKey(QStringLiteral("hideDrawerSavedMessages"), setHideDrawerSavedMessages);
		readBoolKey(QStringLiteral("hideDrawerNightMode"), setHideDrawerNightMode);
		readBoolKey(QStringLiteral("allowLocalCopyInProtectedChats"), setAllowLocalCopyInProtectedChats);
		readBoolKey(QStringLiteral("expandedAccountLimit"), setExpandedAccountLimit);
		if (const auto val = o.value(QStringLiteral("doubleClickAction")); val.isDouble()) {
			const auto raw = std::clamp(
				val.toInt(),
				static_cast<int>(DoubleClickAction::UpstreamDefault),
				static_cast<int>(DoubleClickAction::Disabled));
			setDoubleClickAction(static_cast<DoubleClickAction>(raw));
			++powerCount;
		}
		readBoolKey(QStringLiteral("shadowbanEnabled"), setShadowbanEnabled);
		readBoolKey(QStringLiteral("spamFilterEnabled"), setSpamFilterEnabled);
	}

	const auto resolveAccount = [accountId](const QJsonObject &o) -> AccountId {
		if (accountId != 0) {
			return accountId;
		}
		return static_cast<AccountId>(o.value(QStringLiteral("accountId")).toInteger());
	};

	std::vector<ShadowbanEntry> incomingShadowbans;
	if (const auto v = root.value(QStringLiteral("shadowbans")); v.isArray()) {
		for (const auto &item : v.toArray()) {
			if (!item.isObject()) {
				continue;
			}
			const auto o = item.toObject();
			ShadowbanEntry entry;
			entry.accountId = resolveAccount(o);
			entry.peerId = static_cast<PeerId>(o.value(QStringLiteral("peerId")).toInteger());
			entry.label = o.value(QStringLiteral("label")).toString();
			entry.createdAt = static_cast<std::int64_t>(
				o.value(QStringLiteral("createdAt")).toInteger(nowUnix()));
			if (entry.accountId != 0 && entry.peerId != 0) {
				incomingShadowbans.push_back(std::move(entry));
			}
		}
	}

	std::vector<CompiledSpamRule> incomingFilters;
	if (const auto v = root.value(QStringLiteral("spamFilters")); v.isArray()) {
		for (const auto &item : v.toArray()) {
			if (!item.isObject()) {
				continue;
			}
			const auto o = item.toObject();
			const auto pattern = o.value(QStringLiteral("pattern")).toString();
			const auto isRegex = o.value(QStringLiteral("isRegex")).toBool(false);
			const auto enabled = o.value(QStringLiteral("enabled")).toBool(true);
			if (pattern.trimmed().isEmpty()) {
				continue;
			}
			QRegularExpression rx;
			if (isRegex) {
				rx = compileSpamRegex(pattern);
				if (!rx.isValid()) {
					continue;
				}
			}
			CompiledSpamRule compiled;
			compiled.rule.pattern = pattern;
			compiled.rule.isRegex = isRegex;
			compiled.rule.enabled = enabled;
			compiled.regex = std::move(rx);
			incomingFilters.push_back(std::move(compiled));
		}
	}

	std::vector<BookmarkEntry> incomingBookmarks;
	if (const auto v = root.value(QStringLiteral("bookmarks")); v.isArray()) {
		for (const auto &item : v.toArray()) {
			if (!item.isObject()) {
				continue;
			}
			const auto o = item.toObject();
			BookmarkEntry entry;
			entry.accountId = resolveAccount(o);
			entry.peerId = static_cast<PeerId>(o.value(QStringLiteral("peerId")).toInteger());
			entry.msgId = static_cast<MsgId>(o.value(QStringLiteral("msgId")).toInteger());
			entry.senderName = o.value(QStringLiteral("senderName")).toString();
			entry.peerName = o.value(QStringLiteral("peerName")).toString();
			entry.textPreview = o.value(QStringLiteral("textPreview")).toString();
			entry.msgDate = static_cast<std::int64_t>(
				o.value(QStringLiteral("msgDate")).toInteger());
			entry.createdAt = static_cast<std::int64_t>(
				o.value(QStringLiteral("createdAt")).toInteger(nowUnix()));
			if (entry.accountId != 0 && entry.peerId != 0 && entry.msgId != 0) {
				incomingBookmarks.push_back(std::move(entry));
			}
		}
	}

	std::vector<std::pair<PeerKey, QString>> incomingNotes;
	if (const auto v = root.value(QStringLiteral("peerNotes")); v.isArray()) {
		for (const auto &item : v.toArray()) {
			if (!item.isObject()) {
				continue;
			}
			const auto o = item.toObject();
			const auto acct = resolveAccount(o);
			const auto peer = static_cast<PeerId>(o.value(QStringLiteral("peerId")).toInteger());
			const auto note = o.value(QStringLiteral("note")).toString();
			if (acct != 0 && peer != 0 && !note.trimmed().isEmpty()) {
				incomingNotes.emplace_back(PeerKey{ acct, peer }, note);
			}
		}
	}

	std::vector<ReminderEntry> incomingReminders;
	if (const auto v = root.value(QStringLiteral("pendingReminders")); v.isArray()) {
		for (const auto &item : v.toArray()) {
			if (!item.isObject()) {
				continue;
			}
			const auto o = item.toObject();
			ReminderEntry entry;
			entry.accountId = resolveAccount(o);
			entry.peerId = static_cast<PeerId>(o.value(QStringLiteral("peerId")).toInteger());
			entry.msgId = static_cast<MsgId>(o.value(QStringLiteral("msgId")).toInteger());
			entry.peerName = o.value(QStringLiteral("peerName")).toString();
			entry.previewText = o.value(QStringLiteral("previewText")).toString();
			entry.remindAt = static_cast<std::int64_t>(
				o.value(QStringLiteral("remindAt")).toInteger());
			entry.fired = false;
			if (entry.accountId != 0 && entry.peerId != 0 && entry.remindAt > 0) {
				incomingReminders.push_back(std::move(entry));
			}
		}
	}

	auto &s = state();
	{
		const std::lock_guard opLock(s.opMutex);
		if (Database::instance().isOpen()) {
			(void)Database::instance().withHandle<bool>([&](sqlite3 *db) {
				if (!db || !ensureTables(db) || !Database::beginImmediate(db)) {
					return false;
				}
				const auto failRollback = [&] {
					(void)Database::rollback(db);
					return false;
				};

				for (const auto &entry : incomingShadowbans) {
					Statement stmt(db,
						"INSERT INTO spark_shadowbans(account_id, peer_id, label, created_at) "
						"VALUES(?,?,?,?) "
						"ON CONFLICT(account_id, peer_id) DO UPDATE SET label = excluded.label;");
					if (!stmt.ok()
						|| !stmt.bindInt(1, static_cast<std::int64_t>(entry.accountId))
						|| !stmt.bindInt(2, static_cast<std::int64_t>(entry.peerId))
						|| !stmt.bindText(3, entry.label)
						|| !stmt.bindInt(4, entry.createdAt)
						|| !stmt.stepDone()) {
						return failRollback();
					}
				}

				for (auto &item : incomingFilters) {
					Statement stmt(db,
						"INSERT INTO spark_spam_filters(pattern, is_regex, enabled) "
						"VALUES(?,?,?) "
						"ON CONFLICT(pattern, is_regex) DO UPDATE SET enabled = excluded.enabled;");
					if (!stmt.ok()
						|| !stmt.bindText(1, item.rule.pattern)
						|| !stmt.bindBool(2, item.rule.isRegex)
						|| !stmt.bindBool(3, item.rule.enabled)
						|| !stmt.stepDone()) {
						return failRollback();
					}
					Statement idStmt(db,
						"SELECT id FROM spark_spam_filters WHERE pattern = ? AND is_regex = ?;");
					if (idStmt.ok()
						&& idStmt.bindText(1, item.rule.pattern)
						&& idStmt.bindBool(2, item.rule.isRegex)
						&& idStmt.stepRow()) {
						item.rule.id = idStmt.columnInt(0);
					}
				}

				for (auto &entry : incomingBookmarks) {
					Statement stmt(db,
						"INSERT INTO spark_bookmarks("
						"account_id, peer_id, msg_id, sender_name, peer_name, "
						"text_preview, msg_date, created_at) "
						"VALUES(?,?,?,?,?,?,?,?) "
						"ON CONFLICT(account_id, peer_id, msg_id) DO UPDATE SET "
						"sender_name = excluded.sender_name, "
						"peer_name = excluded.peer_name, "
						"text_preview = excluded.text_preview, "
						"msg_date = excluded.msg_date;");
					if (!stmt.ok()
						|| !stmt.bindInt(1, static_cast<std::int64_t>(entry.accountId))
						|| !stmt.bindInt(2, static_cast<std::int64_t>(entry.peerId))
						|| !stmt.bindInt(3, static_cast<std::int64_t>(entry.msgId))
						|| !stmt.bindText(4, entry.senderName)
						|| !stmt.bindText(5, entry.peerName)
						|| !stmt.bindText(6, entry.textPreview)
						|| !stmt.bindInt(7, entry.msgDate)
						|| !stmt.bindInt(8, entry.createdAt)
						|| !stmt.stepDone()) {
						return failRollback();
					}
					Statement idStmt(db,
						"SELECT id FROM spark_bookmarks "
						"WHERE account_id = ? AND peer_id = ? AND msg_id = ?;");
					if (idStmt.ok()
						&& idStmt.bindInt(1, static_cast<std::int64_t>(entry.accountId))
						&& idStmt.bindInt(2, static_cast<std::int64_t>(entry.peerId))
						&& idStmt.bindInt(3, static_cast<std::int64_t>(entry.msgId))
						&& idStmt.stepRow()) {
						entry.id = idStmt.columnInt(0);
					}
				}

				const auto updatedAt = nowUnix();
				for (const auto &[key, note] : incomingNotes) {
					Statement stmt(db,
						"INSERT INTO spark_peer_notes(account_id, peer_id, note, updated_at) "
						"VALUES(?,?,?,?) "
						"ON CONFLICT(account_id, peer_id) DO UPDATE SET "
						"note = excluded.note, updated_at = excluded.updated_at;");
					if (!stmt.ok()
						|| !stmt.bindInt(1, static_cast<std::int64_t>(key.accountId))
						|| !stmt.bindInt(2, static_cast<std::int64_t>(key.peerId))
						|| !stmt.bindText(3, note)
						|| !stmt.bindInt(4, updatedAt)
						|| !stmt.stepDone()) {
						return failRollback();
					}
				}

				for (auto &entry : incomingReminders) {
					Statement existsStmt(db,
						"SELECT id FROM spark_reminders "
						"WHERE account_id = ? AND peer_id = ? AND msg_id = ? "
						"AND remind_at = ? AND fired = 0 LIMIT 1;");
					if (existsStmt.ok()
						&& existsStmt.bindInt(1, static_cast<std::int64_t>(entry.accountId))
						&& existsStmt.bindInt(2, static_cast<std::int64_t>(entry.peerId))
						&& existsStmt.bindInt(3, static_cast<std::int64_t>(entry.msgId))
						&& existsStmt.bindInt(4, entry.remindAt)
						&& existsStmt.stepRow()) {
						entry.id = existsStmt.columnInt(0);
						continue;
					}
					Statement stmt(db,
						"INSERT INTO spark_reminders("
						"account_id, peer_id, msg_id, peer_name, preview_text, remind_at, fired) "
						"VALUES(?,?,?,?,?,?,0);");
					if (!stmt.ok()
						|| !stmt.bindInt(1, static_cast<std::int64_t>(entry.accountId))
						|| !stmt.bindInt(2, static_cast<std::int64_t>(entry.peerId))
						|| !stmt.bindInt(3, static_cast<std::int64_t>(entry.msgId))
						|| !stmt.bindText(4, entry.peerName)
						|| !stmt.bindText(5, entry.previewText)
						|| !stmt.bindInt(6, entry.remindAt)
						|| !stmt.stepDone()) {
						return failRollback();
					}
					entry.id = static_cast<std::int64_t>(sqlite3_last_insert_rowid(db));
				}

				return Database::commit(db);
			});
		}

		const std::lock_guard cacheLock(s.cacheMutex);
		for (auto &entry : incomingShadowbans) {
			const PeerKey key{ entry.accountId, entry.peerId };
			s.shadowbans[key] = std::move(entry);
			++shadowbanCount;
		}
		for (auto &item : incomingFilters) {
			auto matched = false;
			for (auto &existing : s.spamFilters) {
				if (existing.rule.pattern == item.rule.pattern
					&& existing.rule.isRegex == item.rule.isRegex) {
					existing.rule.enabled = item.rule.enabled;
					if (item.rule.id != 0) {
						existing.rule.id = item.rule.id;
					}
					matched = true;
					break;
				}
			}
			if (!matched) {
				if (item.rule.id == 0) {
					item.rule.id = nextFallbackIdLocked(s);
				}
				s.spamFilters.push_back(std::move(item));
			}
			++filterCount;
		}
		for (auto &entry : incomingBookmarks) {
			const PeerMsgKey key{ entry.accountId, entry.peerId, entry.msgId };
			if (entry.id == 0) {
				entry.id = nextFallbackIdLocked(s);
			}
			s.bookmarks[key] = std::move(entry);
			++bookmarkCount;
		}
		for (auto &[key, note] : incomingNotes) {
			s.peerNotes[key] = std::move(note);
			++noteCount;
		}
		for (auto &entry : incomingReminders) {
			auto duplicate = false;
			for (const auto &existing : s.reminders) {
				if (!existing.fired
					&& existing.accountId == entry.accountId
					&& existing.peerId == entry.peerId
					&& existing.msgId == entry.msgId
					&& existing.remindAt == entry.remindAt) {
					duplicate = true;
					break;
				}
			}
			if (!duplicate) {
				if (entry.id == 0) {
					entry.id = nextFallbackIdLocked(s);
				}
				s.reminders.push_back(std::move(entry));
			}
			++reminderCount;
		}
		recomputeNextReminderLocked(s);
	}

	if (const auto v = root.value(QStringLiteral("mediaRadar")); v.isObject()) {
		const auto o = v.toObject();
		if (const auto val = o.value(QStringLiteral("windowBackdropMaterial")); val.isDouble()) {
			const auto raw = std::clamp(
				val.toInt(),
				static_cast<int>(WindowBackdropMaterial::Default),
				static_cast<int>(WindowBackdropMaterial::MicaAlt));
			MediaRadar::setWindowBackdropMaterial(
				static_cast<WindowBackdropMaterial>(raw));
			++radarSettingCount;
		}
		if (const auto val = o.value(QStringLiteral("customMonoFontFamily")); val.isString()) {
			MediaRadar::setCustomMonoFontFamily(val.toString());
			++radarSettingCount;
		}
		if (const auto val = o.value(QStringLiteral("downloadSpeedPreset")); val.isDouble()) {
			const auto raw = std::clamp(
				val.toInt(),
				static_cast<int>(DownloadSpeedPreset::Standard),
				static_cast<int>(DownloadSpeedPreset::Turbo));
			MediaRadar::setDownloadSpeedPreset(
				static_cast<DownloadSpeedPreset>(raw));
			++radarSettingCount;
		}
		if (const auto val = o.value(QStringLiteral("radarEnabled")); val.isBool()) {
			MediaRadar::setRadarEnabled(val.toBool());
			++radarSettingCount;
		}
		if (const auto val = o.value(QStringLiteral("radarTrackMentions")); val.isBool()) {
			MediaRadar::setRadarTrackMentions(val.toBool());
			++radarSettingCount;
		}
		if (const auto val = o.value(QStringLiteral("radarToastEnabled")); val.isBool()) {
			MediaRadar::setRadarToastEnabled(val.toBool());
			++radarSettingCount;
		}
		if (const auto rulesVal = o.value(QStringLiteral("rules")); rulesVal.isArray()) {
			const auto existing = MediaRadar::radarRules();
			for (const auto &item : rulesVal.toArray()) {
				if (!item.isObject()) {
					continue;
				}
				const auto ro = item.toObject();
				const auto pattern = ro.value(QStringLiteral("pattern")).toString();
				const auto isRegex = ro.value(QStringLiteral("isRegex")).toBool(false);
				const auto enabled = ro.value(QStringLiteral("enabled")).toBool(true);
				if (pattern.trimmed().isEmpty()) {
					continue;
				}
				std::int64_t foundId = 0;
				for (const auto &ex : existing) {
					if (ex.pattern == pattern) {
						foundId = ex.id;
						break;
					}
				}
				if (foundId != 0) {
					MediaRadar::setRadarRuleEnabled(foundId, enabled);
					++radarRuleCount;
				} else if (MediaRadar::addRadarRule(pattern, isRegex)) {
					if (!enabled) {
						for (const auto &updated : MediaRadar::radarRules()) {
							if (updated.pattern == pattern) {
								MediaRadar::setRadarRuleEnabled(updated.id, false);
								break;
							}
						}
					}
					++radarRuleCount;
				}
			}
		}
	}

	if (const auto v = root.value(QStringLiteral("themeStudio")); v.isObject()) {
		ThemeStudio::ensureInitialized();
		const auto o = v.toObject();
		if (const auto val = o.value(QStringLiteral("customColorsEnabled")); val.isBool()) {
			ThemeStudio::setCustomColorsEnabled(val.toBool());
			++themeCount;
		}
		if (const auto val = o.value(QStringLiteral("wallpaperEnabled")); val.isBool()) {
			ThemeStudio::setWallpaperEnabled(val.toBool());
			++themeCount;
		}
		if (const auto val = o.value(QStringLiteral("wallpaperPath")); val.isString()) {
			ThemeStudio::setWallpaperPath(val.toString());
			++themeCount;
		}
		if (const auto val = o.value(QStringLiteral("wallpaperDimPercent")); val.isDouble()) {
			ThemeStudio::setWallpaperDimPercent(val.toInt());
			++themeCount;
		}
		if (const auto val = o.value(QStringLiteral("wallpaperBlurRadius")); val.isDouble()) {
			ThemeStudio::setWallpaperBlurRadius(val.toInt());
			++themeCount;
		}
		if (const auto val = o.value(QStringLiteral("surfaceGlassOpacityPercent")); val.isDouble()) {
			ThemeStudio::setSurfaceGlassOpacityPercent(val.toInt());
			++themeCount;
		}
		if (const auto val = o.value(QStringLiteral("sidebarGlassOpacityPercent")); val.isDouble()) {
			ThemeStudio::setSidebarGlassOpacityPercent(val.toInt());
			++themeCount;
		}
		if (const auto val = o.value(QStringLiteral("headerGlassOpacityPercent")); val.isDouble()) {
			ThemeStudio::setHeaderGlassOpacityPercent(val.toInt());
			++themeCount;
		}
		if (const auto val = o.value(QStringLiteral("chatGlassOpacityPercent")); val.isDouble()) {
			ThemeStudio::setChatGlassOpacityPercent(val.toInt());
			++themeCount;
		}
		if (const auto colorsVal = o.value(QStringLiteral("elementColors")); colorsVal.isObject()) {
			ThemeStudio::clearAllElementColors();
			const auto co = colorsVal.toObject();
			constexpr UiElementColorRole kRoles[] = {
				UiElementColorRole::SidebarBg,
				UiElementColorRole::SidebarActiveBg,
				UiElementColorRole::HeaderBg,
				UiElementColorRole::ComposerBg,
				UiElementColorRole::IncomingBubbleBg,
				UiElementColorRole::OutgoingBubbleBg,
				UiElementColorRole::AccentColor,
				UiElementColorRole::PrimaryTextFg,
			};
			for (const auto role : kRoles) {
				const auto key = QString::number(static_cast<int>(role));
				if (const auto cVal = co.value(key); cVal.isString()) {
					const QColor color(cVal.toString());
					if (color.isValid()) {
						ThemeStudio::setElementColor(role, color);
						++themeCount;
					}
				}
			}
		}
		ThemeStudio::applyPaletteOverrides(true);
	}

	if (const auto v = root.value(QStringLiteral("nextGen")); v.isObject()) {
		nextGenCount = NextGen::importBackupState(v.toObject(), accountId);
	}

	if (accountId != 0) {
		if (const auto v = root.value(QStringLiteral("localPremium")); v.isObject()) {
			const auto o = v.toObject();
			const auto readU64 = [&o](const QString &key, bool *presentOut = nullptr) -> std::uint64_t {
				const auto val = o.value(key);
				if (val.isDouble()) {
					if (presentOut) {
						*presentOut = true;
					}
					return static_cast<std::uint64_t>(val.toInteger(0));
				}
				if (val.isString()) {
					bool ok = false;
					const auto parsed = val.toString().toULongLong(&ok);
					if (ok) {
						if (presentOut) {
							*presentOut = true;
						}
						return static_cast<std::uint64_t>(parsed);
					}
				}
				if (presentOut) {
					*presentOut = false;
				}
				return 0;
			};

			bool hasEmojiStatus = false;
			const auto emojiDocId = readU64(
				QStringLiteral("emojiStatusDocId"),
				&hasEmojiStatus);
			if (hasEmojiStatus) {
				LocalPremium::setEmojiStatus(accountId, emojiDocId);
				++localPremiumCount;
			}

			const bool hasNameFields = o.contains(QStringLiteral("hasNameColor"))
				|| o.contains(QStringLiteral("nameColorIndex"))
				|| o.contains(QStringLiteral("nameBgEmojiId"));
			if (hasNameFields) {
				const auto hasColor = o.value(QStringLiteral("hasNameColor")).toBool(false);
				const auto colorIdx = static_cast<std::uint8_t>(
					std::clamp(o.value(QStringLiteral("nameColorIndex")).toInt(0), 0, 255));
				const auto bgEmojiId = readU64(QStringLiteral("nameBgEmojiId"));
				LocalPremium::setNameAppearance(
					accountId,
					hasColor ? std::optional<std::uint8_t>(colorIdx) : std::nullopt,
					bgEmojiId);
				++localPremiumCount;
			}

			const bool hasProfileFields = o.contains(QStringLiteral("hasProfileColor"))
				|| o.contains(QStringLiteral("profileColorIndex"))
				|| o.contains(QStringLiteral("profileBgEmojiId"));
			if (hasProfileFields) {
				const auto hasColor = o.value(QStringLiteral("hasProfileColor")).toBool(false);
				const auto colorIdx = static_cast<std::uint8_t>(
					std::clamp(o.value(QStringLiteral("profileColorIndex")).toInt(0), 0, 255));
				const auto bgEmojiId = readU64(QStringLiteral("profileBgEmojiId"));
				LocalPremium::setProfileAppearance(
					accountId,
					hasColor ? std::optional<std::uint8_t>(colorIdx) : std::nullopt,
					bgEmojiId);
				++localPremiumCount;
			}
		}
	}

	SparkSettings::publish(QStringLiteral("Power.BackupImported"));
	notifyFilterRulesChanged();
	s.bookmarksChangedStream.fire({});

	if (summaryOrError) {
		*summaryOrError = Spark::Tr(
			"Imported %1 Spark setting(s), %2 ghost override(s), %3 power setting(s), "
			"%4 shadowban(s), %5 spam filter(s), %6 bookmark(s), %7 peer note(s), "
			"%8 reminder(s), %9 radar/media setting(s), %10 radar rule(s), "
			"%11 theme studio setting(s), %12 NextGen item(s), %13 local Premium item(s).",
			"Импортировано: %1 настроек Spark, %2 исключений призрака, %3 power-настроек, "
			"%4 теневых банов, %5 спам-фильтров, %6 закладок, %7 заметок, "
			"%8 напоминаний, %9 настроек радара/медиа, %10 правил радара, "
			"%11 настроек темы, %12 элементов NextGen, %13 элементов локального Premium.",
			"Importiert: %1 Spark-Einstellung(en), %2 Geist-Ausnahme(n), %3 Power-Einstellung(en), "
			"%4 Shadowban(s), %5 Spam-Filter, %6 Lesezeichen, %7 Notiz(en), "
			"%8 Erinnerung(en), %9 Radar/Medien-Einstellung(en), %10 Radar-Regel(n), "
			"%11 Theme-Studio-Einstellung(en), %12 NextGen-Element(e), %13 lokales Premium-Element(e).")
			.arg(sparkCount)
			.arg(overrideCount)
			.arg(powerCount)
			.arg(shadowbanCount)
			.arg(filterCount)
			.arg(bookmarkCount)
			.arg(noteCount)
			.arg(reminderCount)
			.arg(radarSettingCount)
			.arg(radarRuleCount)
			.arg(themeCount)
			.arg(nextGenCount)
			.arg(localPremiumCount);
	}
	return true;
}

} // namespace Spark
