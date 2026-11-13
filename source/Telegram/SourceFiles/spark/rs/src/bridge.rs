//! CXX bridge + stable C ABI for the C++20 Spark subsystem (spec §4.2).
//!
//! `#[cxx::bridge]` (below) generates `spark_rs/src/bridge.rs.h` with the nine
//! operations in `namespace spark_rs_ffi`, using rust::String / rust::Vec.
//! The `#[no_mangle] extern "C"` symbols back the `extern "C"` declarations
//! in include/spark_rs.h (including the `spark_rs_init_runtime` anchor).

use libc::c_char;
use std::ffi::{CStr, CString};

// -------------------------------------------------------------------------
// CXX bridge - plain field types so cxxbridge can generate them.
// -------------------------------------------------------------------------
#[cxx::bridge(namespace = "spark_rs_ffi")]
mod ffi {
    /// Exact field-for-field mirror of Spark::PluginMeta subset + CompatProfile.
    /// `profile` is one of: DesktopCompatible, PartialShim, AndroidUiOnly,
    /// Rejected (see spark/spark_types.h :: Spark::CompatProfile).
    struct PluginScanVerdict {
        id: String,
        name: String,
        sdk_version: String,
        profile: String,
        rejection_reason: String,
        warnings_json: String,
        android_ui_hooks: i64,
        telegram_ui_hooks: i64,
        valid: bool,
    }

    /// int8[384] embedding carried as 384 bytes (bit-preserving cast).
    struct EmbeddingBytes {
        data: Vec<u8>,
    }

    /// 0 = Equal, 1 = Delete, 2 = Insert (similar::ChangeTag).
    struct DiffLine {
        tag: i8,
        text: String,
    }

    /// RRF-fused hit, mirrors Spark::SearchHit.
    struct RrfHit {
        row_id: i64,
        peer_id: i64,
        msg_id: i64,
        score: f64,
        vector_rank: i64,
        lexical_rank: i64,
    }

    extern "Rust" {
        /// Anchor called from Core::Application::run() (core/application.cpp:312).
        fn init_runtime();
        fn sanitize_url(url: String) -> String;
        fn strip_watermarks(text: String) -> String;
        fn scan_plugin(source: String, path: String) -> PluginScanVerdict;
        fn embed_texts(texts: Vec<String>) -> Vec<EmbeddingBytes>;
        fn diff_revisions(old_text: String, new_text: String) -> Vec<DiffLine>;
        fn ring_put(snapshot_json: String);
        fn ring_take(peer_id: i64, msg_id: i64) -> String;
        fn rrf_fuse(vector_ids: Vec<i64>, lexical_ids: Vec<i64>, k: i64) -> Vec<RrfHit>;
    }
}

// -------------------------------------------------------------------------
// Implementations of the cxx `extern "Rust"` functions.
// -------------------------------------------------------------------------
fn init_runtime() {
    crate::init_runtime();
}

fn sanitize_url(url: String) -> String {
    crate::sanitizer::sanitize_url_text(&url)
}

fn strip_watermarks(text: String) -> String {
    crate::sanitizer::strip_watermarks(&text)
}

fn scan_plugin(source: String, path: String) -> ffi::PluginScanVerdict {
    let report = crate::plugin_scan::scan(&source, &path);
    // Compute borrowed views before moving the report's owned Strings.
    let warnings_json = report.warnings_json();
    ffi::PluginScanVerdict {
        id: report.id,
        name: report.name,
        sdk_version: report.sdk_version,
        profile: report.profile,
        rejection_reason: report.rejection_reason,
        warnings_json,
        android_ui_hooks: report.android_ui_hooks,
        telegram_ui_hooks: report.telegram_ui_hooks,
        valid: report.valid,
    }
}

fn embed_texts(texts: Vec<String>) -> Vec<ffi::EmbeddingBytes> {
    crate::tokenizer::embed_batch(texts)
        .into_iter()
        .map(|embedding| ffi::EmbeddingBytes {
            data: embedding.into_iter().map(|b| b as u8).collect(),
        })
        .collect()
}

fn diff_revisions(old_text: String, new_text: String) -> Vec<ffi::DiffLine> {
    crate::sanitizer::diff_words(&old_text, &new_text)
        .into_iter()
        .map(|line| ffi::DiffLine {
            tag: line.tag,
            text: line.text,
        })
        .collect()
}

fn ring_put(snapshot_json: String) {
    crate::storage::ring_put_json(&snapshot_json);
}

fn ring_take(peer_id: i64, msg_id: i64) -> String {
    crate::storage::ring_take_json(peer_id, msg_id)
}

fn rrf_fuse(vector_ids: Vec<i64>, lexical_ids: Vec<i64>, k: i64) -> Vec<ffi::RrfHit> {
    crate::storage::rrf_fuse_ids(&vector_ids, &lexical_ids, k)
        .into_iter()
        .map(|hit| ffi::RrfHit {
            row_id: hit.row_id,
            peer_id: hit.peer_id,
            msg_id: hit.msg_id,
            score: hit.score,
            vector_rank: hit.vector_rank,
            lexical_rank: hit.lexical_rank,
        })
        .collect()
}

// -------------------------------------------------------------------------
// Stable C ABI (include/spark_rs.h extern "C" block).
// -------------------------------------------------------------------------
#[derive(serde::Serialize)]
struct DiffLineJson {
    tag: i8,
    text: String,
}

/// SAFETY: `p` must be a valid NUL-terminated C string or null.
unsafe fn cstr_to_string(p: *const c_char) -> String {
    if p.is_null() {
        return String::new();
    }
    CStr::from_ptr(p as *const std::os::raw::c_char)
        .to_string_lossy()
        .into_owned()
}

fn to_cstring(s: String) -> *mut c_char {
    match CString::new(s) {
        Ok(c) => c.into_raw() as *mut c_char,
        Err(_) => std::ptr::null_mut(),
    }
}

/// Release a string previously returned by any spark_rs_* C ABI function.
#[no_mangle]
pub extern "C" fn spark_rs_free_string(p: *mut c_char) {
    if !p.is_null() {
        // SAFETY: p was produced by CString::into_raw in to_cstring.
        unsafe {
            drop(CString::from_raw(p as *mut std::os::raw::c_char));
        }
    }
}

#[no_mangle]
pub extern "C" fn spark_rs_init_runtime() {
    crate::init_runtime();
}

#[no_mangle]
pub extern "C" fn spark_rs_sanitize_url(url: *const c_char) -> *mut c_char {
    let s = unsafe { cstr_to_string(url) };
    to_cstring(crate::sanitizer::sanitize_url_text(&s))
}

#[no_mangle]
pub extern "C" fn spark_rs_strip_watermarks(text: *const c_char) -> *mut c_char {
    let s = unsafe { cstr_to_string(text) };
    to_cstring(crate::sanitizer::strip_watermarks(&s))
}

#[no_mangle]
pub extern "C" fn spark_rs_scan_plugin(
    source: *const c_char,
    path: *const c_char,
) -> *mut c_char {
    let src = unsafe { cstr_to_string(source) };
    let p = unsafe { cstr_to_string(path) };
    to_cstring(crate::plugin_scan::scan(&src, &p).to_json())
}

#[no_mangle]
pub extern "C" fn spark_rs_tokenize(
    path: *const c_char,
    text: *const c_char,
    max_length: i64,
) -> *mut c_char {
    std::panic::catch_unwind(|| {
        let path = unsafe { cstr_to_string(path) };
        let text = unsafe { cstr_to_string(text) };
        let Some(max_length) = usize::try_from(max_length).ok() else {
            return std::ptr::null_mut();
        };
        let Ok(encoded) = crate::hf_tokenizer::encode(&path, &text, max_length) else {
            return std::ptr::null_mut();
        };
        match serde_json::to_string(&encoded) {
            Ok(json) => to_cstring(json),
            Err(_) => std::ptr::null_mut(),
        }
    }).unwrap_or(std::ptr::null_mut())
}

#[no_mangle]
pub extern "C" fn spark_rs_embed_texts(texts_json: *const c_char) -> *mut c_char {
    let s = unsafe { cstr_to_string(texts_json) };
    let texts: Vec<String> = serde_json::from_str(&s).unwrap_or_default();
    let embeddings = crate::tokenizer::embed_batch(texts);
    to_cstring(serde_json::to_string(&embeddings).unwrap_or_else(|_| "[]".to_string()))
}

#[no_mangle]
pub extern "C" fn spark_rs_diff_revisions(
    old_text: *const c_char,
    new_text: *const c_char,
) -> *mut c_char {
    let old = unsafe { cstr_to_string(old_text) };
    let new = unsafe { cstr_to_string(new_text) };
    let lines: Vec<DiffLineJson> = crate::sanitizer::diff_words(&old, &new)
        .into_iter()
        .map(|line| DiffLineJson {
            tag: line.tag,
            text: line.text,
        })
        .collect();
    to_cstring(serde_json::to_string(&lines).unwrap_or_else(|_| "[]".to_string()))
}

#[no_mangle]
pub extern "C" fn spark_rs_ring_put(snapshot_json: *const c_char) {
    let s = unsafe { cstr_to_string(snapshot_json) };
    crate::storage::ring_put_json(&s);
}

#[no_mangle]
pub extern "C" fn spark_rs_ring_take(peer_id: i64, msg_id: i64) -> *mut c_char {
    to_cstring(crate::storage::ring_take_json(peer_id, msg_id))
}

#[no_mangle]
pub extern "C" fn spark_rs_rrf_fuse(
    vector_ids_json: *const c_char,
    lexical_ids_json: *const c_char,
    k: i64,
) -> *mut c_char {
    let v = unsafe { cstr_to_string(vector_ids_json) };
    let l = unsafe { cstr_to_string(lexical_ids_json) };
    let vector_ids: Vec<i64> = serde_json::from_str(&v).unwrap_or_default();
    let lexical_ids: Vec<i64> = serde_json::from_str(&l).unwrap_or_default();
    let hits = crate::storage::rrf_fuse_ids(&vector_ids, &lexical_ids, k);
    to_cstring(serde_json::to_string(&hits).unwrap_or_else(|_| "[]".to_string()))
}
