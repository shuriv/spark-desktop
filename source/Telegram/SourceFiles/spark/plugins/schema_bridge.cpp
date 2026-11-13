// Spark Desktop - Module C.3: MTProto TL-schema <-> Python proxy bridge.
#include "spark/plugins/schema_bridge.h"

#include <pybind11/pybind11.h>
#include <pybind11/stl.h>

#include <QtCore/QJsonArray>
#include <QtCore/QJsonObject>
#include <QtCore/QJsonValue>
#include <QtCore/QStringList>

#include <cmath>
#include <cstdint>
#include <string>

// Generated at build time from api.tl; when present it supersedes the checked-
// in fallback table below. The generator emits namespace spark_tl with
//   inline const std::unordered_map<mtpTypeId, std::string_view> kSparkTlNames
// and the reverse kSparkTlIds map.
#if __has_include("spark_tl_names_generated.h")
#include "spark_tl_names_generated.h"
#define SPARK_HAS_GENERATED_TL 1
#endif

// Spark includes
#include "spark/spark_types.h"

namespace py = pybind11;

namespace Spark {
namespace Plugins {
namespace {

// Deterministic crc32 of "<constructor> = TLObject" (identical rule used by
// generate_tl_names.py for constructors without an explicit #id). A real
// api.tl build supplies the true constructor ids via the generated header.
constexpr MtpTypeId kIdMessagesSetTyping = 0x55B20DEDU;
constexpr MtpTypeId kIdMessagesReadHistory = 0x3ABAAC1BU;
constexpr MtpTypeId kIdAccountUpdateStatus = 0x3B7E5AC4U;
constexpr MtpTypeId kIdMessagesSendMessage = 0xD04F5E62U;
constexpr MtpTypeId kIdUpdateNewMessage = 0x2B69CACEU;
constexpr MtpTypeId kIdUpdateDeleteMessages = 0x466791AEU;

constexpr char kProxyModuleSource[] = R"PY(
class _MtpProxy:
	"""Writable, dict-backed proxy for a TL object's mutable attributes.

	Plugins can read `proxy.peer` and assign `proxy.peer = ...` freely; the
	C++ host reads the final values back with to_dict(). No MTProto wire flags
	are ever mutated by this object.
	"""

	def __init__(self, tl_name, fields):
		object.__setattr__(self, "_tl_name", tl_name)
		object.__setattr__(self, "_fields", dict(fields))

	def __getattr__(self, name):
		try:
			return self._fields[name]
		except KeyError:
			raise AttributeError(name)

	def __setattr__(self, name, value):
		if name.startswith("_"):
			object.__setattr__(self, name, value)
		else:
			self._fields[name] = value

	def to_dict(self):
		return dict(self._fields)

	def __repr__(self):
		return "<%s %r>" % (self._tl_name, self._fields)
)PY";

[[nodiscard]] QString normalizeTlName(const QString &cppTypeName) {
	QString work = cppTypeName;
	if (work.startsWith(QStringLiteral("TL_"))) {
		work = work.mid(3);
	} else if (work.startsWith(QStringLiteral("MTPD"))) {
		work = work.mid(4);
	} else if (work.startsWith(QStringLiteral("MTP"))) {
		work = work.mid(3);
	}
	work.replace(QLatin1Char('.'), QLatin1Char('_'));
	QStringList parts = work.split(QLatin1Char('_'), Qt::KeepEmptyParts);
	for (QString &part : parts) {
		if (!part.isEmpty()) {
			part[0] = part.at(0).toLower();
		}
	}
	return QStringLiteral("TL_") + parts.join(QLatin1Char('_'));
}

} // namespace

SchemaBridge &SchemaBridge::instance() {
	static SchemaBridge bridge;
	return bridge;
}

std::unordered_map<MtpTypeId, std::string_view> SchemaBridge::tlNames() const {
	std::unordered_map<MtpTypeId, std::string_view> result;
#if defined(SPARK_HAS_GENERATED_TL)
	for (const auto &[id, name] : spark_tl::kSparkTlNames) {
		result.emplace(static_cast<MtpTypeId>(id), name);
	}
#else
	result.emplace(kIdMessagesSetTyping, "TL_messages_setTyping");
	result.emplace(kIdMessagesReadHistory, "TL_messages_readHistory");
	result.emplace(kIdAccountUpdateStatus, "TL_account_updateStatus");
	result.emplace(kIdMessagesSendMessage, "TL_messages_sendMessage");
	result.emplace(kIdUpdateNewMessage, "TL_updateNewMessage");
	result.emplace(kIdUpdateDeleteMessages, "TL_updateDeleteMessages");
#endif
	return result;
}

QString SchemaBridge::tlNameFor(MtpTypeId id) const {
	const auto names = tlNames();
	const auto it = names.find(id);
	if (it != names.end()) {
		return QString::fromUtf8(it->second.data(), int(it->second.size()));
	}
	return QStringLiteral("TL_unknown_%1").arg(static_cast<qulonglong>(id), 0, 16);
}

QString SchemaBridge::tlNameFor(const QString &cppTypeName) const {
	const QString normalized = normalizeTlName(cppTypeName);
	const auto names = tlNames();
	for (const auto &[id, name] : names) {
		if (QString::fromUtf8(name.data(), int(name.size())) == normalized) {
			return normalized;
		}
	}
	// Unknown constructor: still produce a well-formed TL_* name.
	return normalized;
}

std::optional<MtpTypeId> SchemaBridge::mtpTypeIdFor(const QString &tlName) const {
	const QString normalized = normalizeTlName(tlName);
	const auto names = tlNames();
	for (const auto &[id, name] : names) {
		if (QString::fromUtf8(name.data(), int(name.size())) == normalized) {
			return id;
		}
	}
	return std::nullopt;
}

QStringList SchemaBridge::mutableAttributes(const QString &tlName) const {
	const QString name = normalizeTlName(tlName);
	if (name == QStringLiteral("TL_messages_setTyping")) {
		return { QStringLiteral("peer"), QStringLiteral("top_msg_id"),
			QStringLiteral("action") };
	}
	if (name == QStringLiteral("TL_messages_readHistory")) {
		return { QStringLiteral("peer"), QStringLiteral("max_id") };
	}
	if (name == QStringLiteral("TL_account_updateStatus")) {
		return { QStringLiteral("offline") };
	}
	if (name == QStringLiteral("TL_messages_sendMessage")) {
		return { QStringLiteral("peer"), QStringLiteral("message"),
			QStringLiteral("reply_to"), QStringLiteral("entities"),
			QStringLiteral("no_webpage"), QStringLiteral("silent") };
	}
	if (name == QStringLiteral("TL_updateNewMessage")) {
		return { QStringLiteral("message"), QStringLiteral("pts"),
			QStringLiteral("pts_count") };
	}
	if (name == QStringLiteral("TL_updateDeleteMessages")) {
		return { QStringLiteral("messages"), QStringLiteral("pts"),
			QStringLiteral("pts_count") };
	}
	return {};
}

void SchemaBridge::ensureProxyClass() const {
	py::module_ sys = py::module_::import("sys");
	py::object modules = sys.attr("modules");
	const py::object key = py::str("_spark_schema_proxy");
	if (modules.attr("__contains__")(key).cast<bool>()) {
		return;
	}
	py::dict scope;
	py::exec(kProxyModuleSource, scope, scope);
	py::object mod = py::module_::import("types")
		.attr("ModuleType")(py::str("_spark_schema_proxy"));
	mod.attr("__dict__").attr("update")(scope);
	modules.attr("__setitem__")(key, mod);
}

pybind11::object SchemaBridge::makeProxy(
		const QString &tlName,
		const QJsonObject &fields) const {
	pybind11::gil_scoped_acquire gil;
	ensureProxyClass();
	py::module_ mod = py::module_::import("_spark_schema_proxy");
	py::object cls = mod.attr("_MtpProxy");
	py::dict pyFields;
	for (auto it = fields.constBegin(); it != fields.constEnd(); ++it) {
		pyFields[py::str(it.key().toStdString())] = jsonToPy(it.value());
	}
	return cls(py::str(normalizeTlName(tlName).toStdString()), pyFields);
}

QJsonObject SchemaBridge::toFields(const pybind11::object &proxy) const {
	pybind11::gil_scoped_acquire gil;
	QJsonObject result;
	if (proxy.is_none()) {
		return result;
	}
	py::object dict;
	if (py::hasattr(proxy, "to_dict")) {
		dict = proxy.attr("to_dict")();
	} else if (py::isinstance<py::dict>(proxy)) {
		dict = proxy;
	} else if (py::hasattr(proxy, "__dict__")) {
		dict = proxy.attr("__dict__");
	} else {
		return result;
	}
	const py::dict d = dict.cast<py::dict>();
	for (auto item : d) {
		const std::string key = item.first.cast<std::string>();
		if (key.empty() || key.front() == '_') {
			continue; // internal proxy state
		}
		result.insert(QString::fromStdString(key), pyToJson(item.second));
	}
	return result;
}

pybind11::object SchemaBridge::jsonToPy(const QJsonValue &value) {
	// GIL is held by the caller (makeProxy / invokeMenuItem).
	if (value.isNull() || value.isUndefined()) {
		return py::none();
	}
	if (value.isBool()) {
		return py::bool_(value.toBool());
	}
	if (value.isDouble()) {
		const double number = value.toDouble();
		if (std::floor(number) == number
			&& number >= -9.0e18 && number <= 9.0e18) {
			return py::int_(static_cast<std::int64_t>(number));
		}
		return py::float_(number);
	}
	if (value.isString()) {
		return py::str(value.toString().toStdString());
	}
	if (value.isArray()) {
		py::list list;
		for (const QJsonValue &element : value.toArray()) {
			list.append(jsonToPy(element));
		}
		return list;
	}
	if (value.isObject()) {
		py::dict dict;
		const QJsonObject object = value.toObject();
		for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
			dict[py::str(it.key().toStdString())] = jsonToPy(it.value());
		}
		return dict;
	}
	return py::none();
}

QJsonValue SchemaBridge::pyToJson(const pybind11::handle &value) {
	// GIL is held by the caller (toFields).
	if (value.is_none()) {
		return QJsonValue(QJsonValue::Null);
	}
	if (py::isinstance<py::bool_>(value)) {
		return QJsonValue(value.cast<bool>());
	}
	if (py::isinstance<py::int_>(value)) {
		return QJsonValue(static_cast<qint64>(value.cast<std::int64_t>()));
	}
	if (py::isinstance<py::float_>(value)) {
		return QJsonValue(value.cast<double>());
	}
	if (py::isinstance<py::str>(value)) {
		return QJsonValue(
			QString::fromStdString(value.cast<std::string>()));
	}
	if (py::isinstance<py::list>(value)
		|| py::isinstance<py::tuple>(value)
		|| py::isinstance<py::set>(value)) {
		QJsonArray array;
		const py::object iterable = py::reinterpret_borrow<py::object>(value);
		for (const py::handle &element : iterable) {
			array.append(pyToJson(element));
		}
		return array;
	}
	if (py::isinstance<py::dict>(value)) {
		QJsonObject object;
		const py::dict dict = value.cast<py::dict>();
		for (auto item : dict) {
			object.insert(
				QString::fromStdString(item.first.cast<std::string>()),
				pyToJson(item.second));
		}
		return object;
	}
	// Unknown Python object: stringify so no data is silently lost.
	return QJsonValue(QString::fromStdString(
		py::str(value).cast<std::string>()));
}

} // namespace Plugins
} // namespace Spark
