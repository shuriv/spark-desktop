// Spark Desktop - public C++ facade for the `spark_rs` Rust staticlib.
// PHASE 5 / spec §4. Upstream base: telegramdesktop/tdesktop v7.4.1.
//
// Qt-free header. The C++ Spark subsystem includes this and calls the
// `spark_rs::*` functions below. Two ABI layers are exposed:
//
//   * namespace spark_rs - high-level std::string / std::vector API.
//   * extern "C"         - stable, mangling-free C ABI entry points exported
//                          directly by libspark_rs.a (the Rust #[no_mangle]
//                          symbols in src/bridge.rs).
//
// Additionally, cxx-build generates the CXX bridge header
//     "spark_rs/src/bridge.rs.h"   (namespace spark_rs_ffi)
// exposing the SAME nine operations with rust::String / rust::Vec types.
//
// =====================================================================
// ANCHOR CALL SITE  (defeats staticlib dead-stripping)
// ---------------------------------------------------------------------
// The linker retains the staticlib's bridge symbols only if some C++ object
// references them. cmake/spark_rust.cmake links with:
//     MSVC      /WHOLEARCHIVE:spark_rs
//     GNU/lld   -Wl,--whole-archive -lspark_rs -Wl,--no-whole-archive
//     Apple ld  -Wl,-force_load,spark_rs
// but an explicit, ordinary call is kept as a belt-and-braces anchor:
//
//   Core::Application::run() - the real upstream tdesktop v7.4.1 definition
//   begins at  core/application.cpp:312 : `void Application::run() {`
//
// Insert, as the FIRST statement of that function:
//
//       spark_rs::init_runtime();
//
// init_runtime() is defined inline below and forwards to the extern "C"
// symbol `spark_rs_init_runtime`, which performs the one-time Rust runtime
// initialization (ring buffer, WAL archive, sqlite-vec auto-extension).
// =====================================================================

#pragma once

#include <cstdint>
#include <string>
#include <vector>

// Set by cmake/spark_rust.cmake on every consumer of the Rust backend.
#if defined(SPARK_HAS_SPARK_RS) && !SPARK_HAS_SPARK_RS
#error "spark_rs.h included but SPARK_HAS_SPARK_RS is disabled"
#endif

// ---------------------------------------------------------------------
// C ABI / CXX bridge entry points - #[no_mangle] extern "C" symbols in
// libspark_rs.a (src/bridge.rs). String results are heap C strings owned by
// the Rust side; release them with spark_rs_free_string(). Complex results
// are UTF-8 JSON documents (verdict / embedding / diff / RRF arrays).
// Declared first so the inline adapters below can reference them.
// ---------------------------------------------------------------------
extern "C" {

void spark_rs_init_runtime(void);

char *spark_rs_sanitize_url(const char *url);
char *spark_rs_strip_watermarks(const char *text);
char *spark_rs_scan_plugin(const char *source, const char *path);
char *spark_rs_tokenize(const char *path, const char *text,
                        std::int64_t max_length);
char *spark_rs_embed_texts(const char *texts_json);
char *spark_rs_diff_revisions(const char *old_text, const char *new_text);
void spark_rs_ring_put(const char *snapshot_json);
char *spark_rs_ring_take(std::int64_t peer_id, std::int64_t msg_id);
char *spark_rs_rrf_fuse(const char *vector_ids_json,
                        const char *lexical_ids_json,
                        std::int64_t k);

void spark_rs_free_string(char *s);

} // extern "C"

namespace spark_rs {

// ---- Plain POD mirrors of the cxx shared structs in src/bridge.rs ------
struct PluginScanVerdict {
	std::string id;
	std::string name;
	std::string sdkVersion;
	std::string profile;        // DesktopCompatible | PartialShim | AndroidUiOnly | Rejected
	std::string rejectionReason;
	std::string warningsJson;   // JSON array (kept a String: cxx-plain field)
	std::int64_t androidUiHooks = 0;
	std::int64_t telegramUiHooks = 0;
	bool valid = false;
};

struct EmbeddingBytes {
	// exactly 384 entries; these are the int8 values reinterpreted as bytes
	// (bit-preserving), matching Spark::Embedding = std::vector<std::int8_t>.
	std::vector<std::uint8_t> data;
};

struct DiffLine {
	std::int8_t tag = 0;        // 0 = Equal, 1 = Delete, 2 = Insert
	std::string text;
};

struct RrfHit {
	std::int64_t rowId = 0;
	std::int64_t peerId = 0;
	std::int64_t msgId = 0;
	double score = 0.0;
	std::int64_t vectorRank = 0;
	std::int64_t lexicalRank = 0;
};

namespace detail {
// Adopt a Rust-allocated C string and release it through the Rust allocator.
inline std::string take_string(char *p) {
	std::string out = (p != nullptr) ? p : "";
	if (p != nullptr) {
		spark_rs_free_string(p);
	}
	return out;
}
} // namespace detail

// ---- EXPLICIT ANCHOR: real inline definition -------------------------
inline void init_runtime() {
	spark_rs_init_runtime();
}

// ---- String-only operations: fully implemented inline over the C ABI --
inline std::string sanitize_url(std::string url) {
	return detail::take_string(spark_rs_sanitize_url(url.c_str()));
}
inline std::string strip_watermarks(std::string text) {
	return detail::take_string(spark_rs_strip_watermarks(text.c_str()));
}
inline void ring_put(std::string snapshot_json) {
	spark_rs_ring_put(snapshot_json.c_str());
}
inline std::string ring_take(std::int64_t peer_id, std::int64_t msg_id) {
	return detail::take_string(spark_rs_ring_take(peer_id, msg_id));
}

// ---- Typed operations: declared here, implemented in the Spark subsystem
//      bridge adapter .cpp which marshals to the CXX bridge
//      ("spark_rs/src/bridge.rs.h", namespace spark_rs_ffi) -------------
std::vector<EmbeddingBytes> embed_texts(std::vector<std::string> texts);
std::vector<DiffLine> diff_revisions(std::string old_text, std::string new_text);
PluginScanVerdict scan_plugin(std::string source, std::string path);
std::vector<RrfHit> rrf_fuse(std::vector<std::int64_t> vector_ids,
                            std::vector<std::int64_t> lexical_ids,
                            std::int64_t k);

} // namespace spark_rs
