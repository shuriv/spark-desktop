//! Spark Desktop - Rust backend offload crate (`spark_rs`).
//! PHASE 5 / spec §4. Upstream base: telegramdesktop/tdesktop v7.4.1.
//!
//! Four subsystems are offloaded from the C++ core:
//!   1. `tokenizer`   - NLP tokenization + int8[384] embeddings.
//!   2. `storage`     - sharded L1 ring buffer, WAL persistence, RRF, crypto.
//!   3. `sanitizer`   - URL/watermark sanitizer + revision diffs.
//!   4. `plugin_scan` - native-Rust Python AST pre-scanner.
//! `bridge` exposes them to C++20 through `cxx` and a stable C ABI.

pub mod tokenizer;
pub mod hf_tokenizer;
pub mod storage;
pub mod sanitizer;
pub mod plugin_scan;
pub mod bridge;

use std::sync::{Arc, OnceLock};

// Mirrors the constants in spark/spark_types.h.
pub const EMBED_DIM: usize = 384;
pub const MAX_SNAPSHOTS_PER_PEER: usize = 512;
pub const MAX_SNAPSHOT_BYTES: u64 = 32 * 1024 * 1024;
pub const RRF_K: i64 = 60;

/// LLM GGUF engine selection (spec §4.2). llama.cpp is the DEFAULT
/// high-speed engine; Candle is a STRICTLY optional pure-Rust fallback that
/// carries a 30-40% CPU/Metal throughput penalty. When both features are on,
/// the llama.cpp GGUF path wins (it is the default high-speed engine).
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum LlmEngine {
    LlamaCpp,
    Candle,
    None,
}

pub fn llm_engine() -> LlmEngine {
    if cfg!(feature = "llama-cpp") {
        LlmEngine::LlamaCpp
    } else if cfg!(feature = "pure-rust-candle") {
        LlmEngine::Candle
    } else {
        LlmEngine::None
    }
}

/// One-time global runtime. `init_runtime()` (the C++ anchor) forces it to be
/// constructed early so the staticlib's bridge code is retained by the linker.
pub struct Runtime {
    pub ring: storage::RingStore,
    pub archive: Arc<storage::Archive>,
    pub crypto: storage::ColumnCrypto,
}

impl Runtime {
    fn bootstrap() -> Option<Self> {
        // Register the sqlite-vec auto-extension BEFORE the first connection.
        storage::install_sqlite_vec();
        let crypto = storage::ColumnCrypto::from_env()?;
        let db_path = std::env::var("SPARK_STORAGE_DB").ok()?;
        if db_path.is_empty() {
            return None;
        }
        let archive = Arc::new(storage::Archive::open(&db_path, crypto.clone()));
        let ring = storage::RingStore::new(archive.clone());
        Some(Runtime {
            ring,
            archive,
            crypto,
        })
    }
}

static RUNTIME: OnceLock<Option<Runtime>> = OnceLock::new();

pub fn runtime() -> Option<&'static Runtime> {
    RUNTIME.get_or_init(Runtime::bootstrap).as_ref()
}

/// Explicit anchor called from C++ `Core::Application::run()`
/// (core/application.cpp:312 in upstream tdesktop v7.4.1).
pub fn init_runtime() {
    tokenizer::warm_up();
}
