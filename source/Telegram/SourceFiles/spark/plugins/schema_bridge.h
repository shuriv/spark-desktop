// Spark Desktop - Module C.3: MTProto TL-schema <-> Python proxy bridge.
//
// This class never serializes to the wire and never mutates MTProto wire
// flags. It only builds *local* Python proxy objects so plugin hooks can read
// and rewrite the mutable attributes of an outgoing/incoming TL object before
// the upstream patch applies the (already validated) values.
#pragma once

#include <pybind11/embed.h>

#include <QtCore/QJsonObject>
#include <QtCore/QString>
#include <QtCore/QStringList>

#include <cstdint>
#include <optional>
#include <string_view>
#include <unordered_map>

#if defined(SPARK_DESKTOP_BUILD)
#  if __has_include("mtproto/mtproto_core.h")
#    include "mtproto/mtproto_core.h"
#    define SPARK_HAS_UPSTREAM_MTPTYPEID 1
#  endif
#endif

// Spark includes
#include "spark/spark_types.h"

namespace Spark {
namespace Plugins {

#if defined(SPARK_HAS_UPSTREAM_MTPTYPEID)
// Upstream tdesktop defines `mtpTypeId` (a 32-bit constructor crc).
using MtpTypeId = mtpTypeId;
#else
// Standalone / upstream header layout differs across revisions: mtpTypeId is
// uint32 in every tdesktop scheme, so the exact wire width is preserved.
using MtpTypeId = std::uint32_t;
#endif

class SchemaBridge final {
public:
	[[nodiscard]] static SchemaBridge &instance();

	// Deterministic map generated from api.tl at build time when the generated
	// header is available; otherwise the checked-in six-constructor fallback.
	[[nodiscard]] std::unordered_map<MtpTypeId, std::string_view> tlNames() const;

	// id -> "TL_namespace_constructor" (or "TL_constructor" with no namespace).
	[[nodiscard]] QString tlNameFor(MtpTypeId id) const;
	// "MTPmessages_SetTyping" / "TL_messages_setTyping" / "messages.setTyping"
	// -> "TL_messages_setTyping".
	[[nodiscard]] QString tlNameFor(const QString &cppTypeName) const;
	// Reverse lookup: TL name -> constructor id.
	[[nodiscard]] std::optional<MtpTypeId> mtpTypeIdFor(
		const QString &tlName) const;

	// The mutable attribute set for a given TL name (spec C.3). Used by the
	// upstream patch to decide which fields to expose to Python.
	[[nodiscard]] QStringList mutableAttributes(const QString &tlName) const;

	// Build a writable Python proxy. `fields` is a QJsonObject of the spec's
	// mutable attributes; the returned object supports attribute get/set from
	// Python (dict-backed __getattr__/__setattr__).
	[[nodiscard]] pybind11::object makeProxy(
		const QString &tlName,
		const QJsonObject &fields) const;

	// Read a (possibly modified) proxy back into a QJsonObject.
	[[nodiscard]] QJsonObject toFields(const pybind11::object &proxy) const;

	// JSON <-> py::object helpers (also used by the hook dispatcher).
	[[nodiscard]] static pybind11::object jsonToPy(const QJsonValue &value);
	[[nodiscard]] static QJsonValue pyToJson(const pybind11::handle &value);

private:
	SchemaBridge() = default;
	SchemaBridge(const SchemaBridge &) = delete;
	SchemaBridge &operator=(const SchemaBridge &) = delete;

	void ensureProxyClass() const;
};

} // namespace Plugins
} // namespace Spark
