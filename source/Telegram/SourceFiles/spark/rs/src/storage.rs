//! Subsystem 2 - Sharded L1 ring buffer + vector storage (spec §4.1.2).
//!
//!  * `DashMap<PeerId, RingBuffer>` with 512 msgs/peer and a 32 MB global cap.
//!  * `rusqlite` WAL batched persistence (BEGIN IMMEDIATE / COMMIT,
//!    500 ms / 64 rows) into the schema from spark/storage/spark_schema.h.
//!  * AES-256-GCM column encryption (Argon2id key derivation) before insert.
//!  * sqlite-vec via sqlite3_auto_extension where available, with a pure-SQL
//!    (regular table + Rust cosine) fallback.
//!  * RRF fusion 1/(60+r_vec) + 1/(60+r_fts), k = 60.

use aes_gcm::aead::generic_array::GenericArray;
use aes_gcm::aead::Aead;
use aes_gcm::{Aes256Gcm, KeyInit};
use base64::Engine;
use dashmap::DashMap;
use rand::RngCore;
use rusqlite::ffi as sqlite_ffi;
use rusqlite::{params, Connection};
use serde::{Deserialize, Serialize};
use std::collections::{HashMap, HashSet, VecDeque};
use std::ffi::CString;
use std::os::raw::{c_char, c_int};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex, Once};
use std::time::{Duration, Instant};

use crate::{MAX_SNAPSHOTS_PER_PEER, MAX_SNAPSHOT_BYTES, RRF_K};

pub type PeerId = i64;
pub type MsgId = i64;

// -------------------------------------------------------------------------
// Schema - byte-for-byte the DDL from spark/storage/spark_schema.h.
// -------------------------------------------------------------------------
pub const K_PRAGMAS: &str = r#"
PRAGMA journal_mode = WAL;
PRAGMA synchronous = NORMAL;
PRAGMA temp_store = MEMORY;
PRAGMA foreign_keys = ON;
PRAGMA busy_timeout = 5000;
PRAGMA wal_autocheckpoint = 1000;
"#;

pub const K_CORE_TABLES: &str = r#"
CREATE TABLE IF NOT EXISTS spark_deleted_messages (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    account_id INTEGER NOT NULL,
    peer_id INTEGER NOT NULL,
    topic_root_id INTEGER NOT NULL DEFAULT 0,
    msg_id INTEGER NOT NULL,
    sender_id INTEGER NOT NULL,
    msg_date INTEGER NOT NULL,
    deleted_at INTEGER NOT NULL,
    is_ttl_expired INTEGER NOT NULL DEFAULT 0,
    text_plain TEXT NOT NULL,
    entities_json TEXT NOT NULL,
    reply_to_msg_id INTEGER DEFAULT 0,
    media_path TEXT,
    media_meta_json TEXT,
    UNIQUE(account_id, peer_id, msg_id)
);
CREATE INDEX IF NOT EXISTS idx_spark_del_peer_topic
    ON spark_deleted_messages(account_id, peer_id, topic_root_id, msg_id);
CREATE INDEX IF NOT EXISTS idx_spark_del_date
    ON spark_deleted_messages(deleted_at);

CREATE TABLE IF NOT EXISTS spark_edited_revisions (
    revision_id INTEGER PRIMARY KEY AUTOINCREMENT,
    account_id INTEGER NOT NULL,
    peer_id INTEGER NOT NULL,
    msg_id INTEGER NOT NULL,
    edit_date INTEGER NOT NULL,
    old_text TEXT NOT NULL,
    old_entities_json TEXT NOT NULL,
    old_media_path TEXT
);
CREATE INDEX IF NOT EXISTS idx_spark_rev_lookup
    ON spark_edited_revisions(account_id, peer_id, msg_id);
CREATE INDEX IF NOT EXISTS idx_spark_rev_date
    ON spark_edited_revisions(edit_date);

CREATE TABLE IF NOT EXISTS spark_read_state (
    account_id INTEGER NOT NULL,
    peer_id INTEGER NOT NULL,
    topic_root_id INTEGER NOT NULL DEFAULT 0,
    local_read_inbox_max_id INTEGER NOT NULL DEFAULT 0,
    server_read_inbox_max_id INTEGER NOT NULL DEFAULT 0,
    PRIMARY KEY (account_id, peer_id, topic_root_id)
);

CREATE TABLE IF NOT EXISTS spark_story_reads (
    account_id INTEGER NOT NULL,
    peer_id INTEGER NOT NULL,
    max_story_id INTEGER NOT NULL DEFAULT 0,
    PRIMARY KEY (account_id, peer_id)
);

CREATE TABLE IF NOT EXISTS spark_plugin_settings (
    plugin_id TEXT NOT NULL,
    setting_key TEXT NOT NULL,
    setting_value_json TEXT NOT NULL,
    PRIMARY KEY (plugin_id, setting_key)
);

CREATE TABLE IF NOT EXISTS spark_archive_meta (
    meta_key TEXT PRIMARY KEY,
    meta_value BLOB NOT NULL
);

CREATE TABLE IF NOT EXISTS spark_msg_index (
    msg_rowid INTEGER PRIMARY KEY,
    account_id INTEGER NOT NULL,
    peer_id INTEGER NOT NULL,
    topic_root_id INTEGER NOT NULL DEFAULT 0,
    msg_id INTEGER NOT NULL,
    text_plain TEXT NOT NULL,
    UNIQUE(account_id, peer_id, msg_id)
);
CREATE INDEX IF NOT EXISTS idx_spark_msg_index_peer
    ON spark_msg_index(account_id, peer_id, msg_id);
"#;

// Registered only after sqlite3_vec_init() is installed via the auto-extension.
pub const K_VECTOR_TABLES: &str = r#"
CREATE VIRTUAL TABLE IF NOT EXISTS spark_msg_vec USING vec0(
    msg_rowid INTEGER PRIMARY KEY,
    peer_id INTEGER PARTITION KEY,
    embedding int8[384] distance_metric=cosine
);

CREATE VIRTUAL TABLE IF NOT EXISTS spark_msg_fts USING fts5(
    text_plain,
    peer_id UNINDEXED,
    msg_id UNINDEXED,
    tokenize='trigram'
);
"#;

// Pure-SQL fallback: a regular embedding table + the FTS5 trigram table.
pub const K_FALLBACK_TABLES: &str = r#"
CREATE TABLE IF NOT EXISTS spark_msg_vec_fallback (
    msg_rowid INTEGER PRIMARY KEY,
    peer_id INTEGER NOT NULL,
    embedding BLOB NOT NULL
);

CREATE VIRTUAL TABLE IF NOT EXISTS spark_msg_fts USING fts5(
    text_plain,
    peer_id UNINDEXED,
    msg_id UNINDEXED,
    tokenize='trigram'
);
"#;

pub const K_TABLE_NAMES: [&str; 9] = [
    "spark_deleted_messages",
    "spark_edited_revisions",
    "spark_read_state",
    "spark_story_reads",
    "spark_plugin_settings",
    "spark_archive_meta",
    "spark_msg_index",
    "spark_msg_vec",
    "spark_msg_fts",
];

// -------------------------------------------------------------------------
// sqlite-vec auto-extension (registered where available).
// -------------------------------------------------------------------------
static VEC_AVAILABLE: AtomicBool = AtomicBool::new(false);
static VEC_ONCE: Once = Once::new();

fn vec_extension_path() -> Option<String> {
    if let Ok(p) = std::env::var("SPARK_SQLITE_VEC_PATH") {
        if !p.is_empty() {
            return Some(p);
        }
    }
    option_env!("SPARK_SQLITE_VEC_LIB")
        .map(|s| s.to_string())
        .filter(|s| !s.is_empty())
}

/// sqlite3_auto_extension entry point: SQLite invokes this for every new
/// connection. When a loadable sqlite-vec extension is configured, it is
/// loaded here (registering the vec0 module); otherwise we leave
/// VEC_AVAILABLE false and the pure-SQL fallback is used.
unsafe extern "C" fn vec0_auto_entry(
    db: *mut sqlite_ffi::sqlite3,
    _pz_err: *mut *mut c_char,
    _api: *const sqlite_ffi::sqlite3_api_routines,
) -> c_int {
    if let Some(path) = vec_extension_path() {
        if let Ok(cpath) = CString::new(path) {
            sqlite_ffi::sqlite3_enable_load_extension(db, 1);
            let entry_point = b"sqlite3_vec_init\0";
            let rc = sqlite_ffi::sqlite3_load_extension(
                db,
                cpath.as_ptr(),
                entry_point.as_ptr() as *const c_char,
                std::ptr::null_mut(),
            );
            if rc == sqlite_ffi::SQLITE_OK {
                VEC_AVAILABLE.store(true, Ordering::SeqCst);
            }
        }
    }
    sqlite_ffi::SQLITE_OK
}

/// Register the sqlite-vec auto-extension once. Idempotent.
pub fn install_sqlite_vec() {
    VEC_ONCE.call_once(|| {
        // SAFETY: vec0_auto_entry matches the sqlite3_auto_extension callback
        // signature exactly (verified against the bundled SQLite bindings).
        let _ = unsafe { sqlite_ffi::sqlite3_auto_extension(Some(vec0_auto_entry)) };
    });
}

pub fn vec0_available() -> bool {
    VEC_AVAILABLE.load(Ordering::SeqCst)
}

// -------------------------------------------------------------------------
// AES-256-GCM column crypto (Argon2id key derivation).
// -------------------------------------------------------------------------
#[derive(Clone)]
pub struct ColumnCrypto {
    key: [u8; 32],
}

impl ColumnCrypto {
    /// Derive the 32-byte key from the runtime passcode (production: derived
    /// from Core::PasscodeLock per spark_schema.h) using Argon2id.
    pub fn from_key(key: [u8; 32]) -> Self {
        ColumnCrypto { key }
    }

    pub fn from_env() -> Option<Self> {
        let passcode = std::env::var("SPARK_PASSCODE").ok()?;
        let salt = base64::engine::general_purpose::STANDARD.decode(
            std::env::var("SPARK_ARCHIVE_SALT").ok()?).ok()?;
        if passcode.is_empty() || salt.len() < 16 {
            return None;
        }
        let params = argon2::Params::new(19456, 2, 1, Some(32)).ok()?;
        let argon = argon2::Argon2::new(
            argon2::Algorithm::Argon2id,
            argon2::Version::V0x13,
            params,
        );
        let mut key = [0u8; 32];
        argon.hash_password_into(passcode.as_bytes(), &salt, &mut key).ok()?;
        Some(ColumnCrypto::from_key(key))
    }

    /// Encrypt a column -> base64( 12-byte nonce || AES-256-GCM ciphertext+tag ).
    pub fn encrypt(&self, plaintext: &str) -> String {
        let mut nonce = [0u8; 12];
        let mut rng = rand::rngs::OsRng;
        rng.fill_bytes(&mut nonce);
        let cipher = Aes256Gcm::new_from_slice(&self.key).expect("32-byte AES-256 key");
        let nonce_ga = GenericArray::from_slice(&nonce);
        let ciphertext = cipher
            .encrypt(nonce_ga, plaintext.as_bytes())
            .expect("AES-256-GCM encryption");
        let mut blob = Vec::with_capacity(12 + ciphertext.len());
        blob.extend_from_slice(&nonce);
        blob.extend_from_slice(&ciphertext);
        base64::engine::general_purpose::STANDARD.encode(&blob)
    }

    /// Reverse of `encrypt`; returns None on a malformed / tampered value.
    pub fn decrypt(&self, blob: &str) -> Option<String> {
        let data = base64::engine::general_purpose::STANDARD
            .decode(blob)
            .ok()?;
        if data.len() < 12 {
            return None;
        }
        let (nonce, ciphertext) = data.split_at(12);
        let cipher = Aes256Gcm::new_from_slice(&self.key).ok()?;
        let plaintext = cipher
            .decrypt(GenericArray::from_slice(nonce), ciphertext)
            .ok()?;
        String::from_utf8(plaintext).ok()
    }
}

// -------------------------------------------------------------------------
// L1 ring buffer.
// -------------------------------------------------------------------------
/// JSON payload copied into the L1 ring on message receive - the Rust mirror
/// of Spark::MessageSnapshot (camelCase JSON, extra DB-only fields default).
#[derive(Clone, Debug, Default, Serialize, Deserialize)]
#[serde(rename_all = "camelCase", default)]
pub struct MessageSnapshot {
    pub account_id: i64,
    pub peer_id: i64,
    pub topic_root_id: i64,
    pub msg_id: i64,
    pub sender_id: i64,
    pub date: i64,
    pub ttl_period: i64,
    pub reply_to_msg_id: i64,
    pub text_plain: String,
    pub entities_json: String,
    pub media_path: String,
    pub media_meta_json: String,
}

impl MessageSnapshot {
    #[inline]
    pub fn valid(&self) -> bool {
        self.msg_id != 0 && self.peer_id != 0
    }

    /// Conservative owned-heap estimate (matches MessageSnapshot::memoryFootprint).
    pub fn footprint(&self) -> u64 {
        let base = std::mem::size_of::<Self>() as u64;
        base + (self.text_plain.len() as u64) * 2
            + self.entities_json.len() as u64
            + (self.media_path.len() as u64) * 2
            + self.media_meta_json.len() as u64
    }
}

#[derive(Default)]
struct RingBuffer {
    /// `(stable entry seq, snapshot)` in insertion order.
    entries: VecDeque<(u64, MessageSnapshot)>,
    bytes: u64,
}

impl RingBuffer {
    /// Insert one snapshot, honouring the per-peer count ceiling. Returns the
    /// `(seq, footprint)` of every entry dropped by that ceiling so the owner
    /// can retire their FIFO slots and global bytes.
    fn push(&mut self, seq: u64, snap: MessageSnapshot) -> Vec<(u64, u64)> {
        self.bytes += snap.footprint();
        self.entries.push_back((seq, snap));
        let mut dropped = Vec::new();
        while self.entries.len() > MAX_SNAPSHOTS_PER_PEER {
            let Some((old_seq, old)) = self.entries.pop_front() else {
                break;
            };
            let footprint = old.footprint();
            self.bytes -= footprint;
            dropped.push((old_seq, footprint));
        }
        dropped
    }

    /// Remove the oldest entry holding `msg_id`. Bytes are corrected by the
    /// removed entry's own footprint, which is exact and constant-time.
    fn take(&mut self, msg_id: MsgId) -> Option<(u64, MessageSnapshot)> {
        let pos = self.entries.iter().position(|(_, s)| s.msg_id == msg_id)?;
        let (seq, snap) = self.entries.remove(pos)?;
        self.bytes -= snap.footprint();
        self.shrink_if_sparse();
        Some((seq, snap))
    }

    /// Remove the entry with this exact seq, if it is still resident.
    fn remove_seq(&mut self, seq: u64) -> Option<MessageSnapshot> {
        let pos = self.entries.iter().position(|(s, _)| *s == seq)?;
        let (_, snap) = self.entries.remove(pos)?;
        self.bytes -= snap.footprint();
        self.shrink_if_sparse();
        Some(snap)
    }

    fn is_empty(&self) -> bool {
        self.entries.is_empty()
    }

    /// Release a retained `VecDeque` allocation that is no longer proportional
    /// to what the ring holds, so a deep fill followed by a drain cannot pin a
    /// large sparse buffer. Called on removal paths only, and only once the
    /// capacity is disproportionately large, so the `shrink_to_fit` realloc is
    /// amortised rather than paid per take.
    fn shrink_if_sparse(&mut self) {
        const SPARSE_SLACK: usize = 64;
        if self.entries.capacity() > 4 * self.entries.len() + SPARSE_SLACK {
            self.entries.shrink_to_fit();
        }
    }
}

/// Global cache bookkeeping. Exactly one of these lives behind
/// `RingStore::order`, which is the sole writer of `global_bytes`, so cache
/// mutation and accounting sampling share one lock domain.
#[derive(Default)]
struct OrderState {
    /// `(seq, peer, msg)` in insertion order. Slots whose seq is no longer in
    /// `live` are tombstones, reclaimed by `compact`.
    fifo: VecDeque<(u64, PeerId, MsgId)>,
    live: HashSet<u64>,
    global_bytes: u64,
    next_seq: u64,
}

impl OrderState {
    fn retire(&mut self, seq: u64, footprint: u64) {
        self.live.remove(&seq);
        self.global_bytes -= footprint;
    }

    /// Reclaim tombstoned FIFO slots once they dominate, keeping the metadata
    /// bounded no matter how many put/take or per-peer overflow cycles run.
    fn compact(&mut self) {
        const SLACK: usize = 1024;
        if self.fifo.len() > 2 * self.live.len() + SLACK {
            let live = &self.live;
            self.fifo.retain(|(seq, _, _)| live.contains(seq));
        }
    }
}

pub struct RingStore {
    by_peer: DashMap<PeerId, RingBuffer>,
    order: Mutex<OrderState>,
    archive: Arc<Archive>,
}

impl RingStore {
    pub fn new(archive: Arc<Archive>) -> Self {
        RingStore {
            by_peer: DashMap::new(),
            order: Mutex::new(OrderState::default()),
            archive,
        }
    }

    /// Drop a peer's map entry once its ring is empty, releasing the `VecDeque`
    /// allocation it retained. `remove_if` re-checks emptiness under the shard
    /// write lock, so a concurrently added entry can never be removed.
    ///
    /// Every caller holds `order` (the sole writer of the cache), so this takes
    /// `order` then shard - the same order as every other path, never the
    /// inverse. The shard guard the caller used must be dropped beforehand.
    fn reclaim_peer_if_empty(&self, peer: PeerId) {
        let _ = self.by_peer.remove_if(&peer, |_, rb| rb.is_empty());
    }

    /// Drop the oldest live entry. Lock order is always `order` then shard.
    fn evict_oldest(&self, order: &mut OrderState) -> u64 {
        while let Some((seq, peer, _)) = order.fifo.pop_front() {
            let mut freed = 0u64;
            // The guard is released at the end of this block so the reclaim
            // below can re-lock the same shard without self-deadlocking.
            {
                let mut guard = self.by_peer.get_mut(&peer);
                if let Some(rb) = guard.as_mut() {
                    if let Some(snap) = rb.remove_seq(seq) {
                        freed = snap.footprint();
                    }
                }
            }
            if freed > 0 {
                order.retire(seq, freed);
                // A peer drained by the global ceiling must not leave an empty
                // buffer (and its allocation) behind in the map.
                self.reclaim_peer_if_empty(peer);
                return freed;
            }
            // Tombstone (taken, or dropped by the per-peer ceiling), or a seq
            // that has been superseded - never evict by (peer, msg_id).
            order.live.remove(&seq);
        }
        0
    }

    fn enforce_cap(&self, order: &mut OrderState) {
        while order.global_bytes > MAX_SNAPSHOT_BYTES {
            if self.evict_oldest(order) == 0 {
                break;
            }
        }
        order.compact();
    }

    /// Parse a snapshot JSON, enqueue it for WAL persistence, insert into the
    /// per-peer ring, and enforce the 32 MB global ceiling.
    pub fn put_json(&self, json: &str) {
        let snap: MessageSnapshot = match serde_json::from_str(json) {
            Ok(s) => s,
            Err(_) => return,
        };
        if !snap.valid() {
            return;
        }
        let footprint = snap.footprint();
        // Refused before it reaches the cache or the archive queue, so the
        // entries already cached stay untouched.
        if footprint > MAX_SNAPSHOT_BYTES {
            return;
        }
        let peer = snap.peer_id;
        let msg = snap.msg_id;

        // Receiving performs zero SQLite writes: the row is only queued and
        // flushed by flush() at 500 ms / 64 rows.
        self.archive.enqueue(snap.clone());

        let mut order = self.order.lock().unwrap_or_else(|e| e.into_inner());
        let seq = order.next_seq;
        order.next_seq += 1;
        let dropped = {
            let mut rb = self.by_peer.entry(peer).or_insert_with(RingBuffer::default);
            rb.push(seq, snap)
        };
        for (old_seq, old_footprint) in dropped {
            order.retire(old_seq, old_footprint);
        }
        order.live.insert(seq);
        order.global_bytes += footprint;
        order.fifo.push_back((seq, peer, msg));
        self.enforce_cap(&mut order);
    }

    /// Remove and return a snapshot as JSON (empty string when absent).
    pub fn take_json(&self, peer: PeerId, msg: MsgId) -> String {
        let mut order = self.order.lock().unwrap_or_else(|e| e.into_inner());
        // The shard guard is released at the end of this block: the reclaim
        // below re-locks the same shard, so it must not be held here.
        let taken = {
            let mut guard = self.by_peer.get_mut(&peer);
            match guard.as_mut() {
                Some(rb) => rb.take(msg),
                None => None,
            }
        };
        let Some((seq, snap)) = taken else {
            return String::new();
        };
        order.retire(seq, snap.footprint());
        order.compact();
        self.reclaim_peer_if_empty(peer);
        serde_json::to_string(&snap).unwrap_or_default()
    }
}

// -------------------------------------------------------------------------
// WAL batched persistence.
// -------------------------------------------------------------------------
const INSERT_DELETED_SQL: &str = "INSERT OR REPLACE INTO spark_deleted_messages \
 (account_id, peer_id, topic_root_id, msg_id, sender_id, msg_date, deleted_at, \
  is_ttl_expired, text_plain, entities_json, reply_to_msg_id, media_path, media_meta_json) \
 VALUES (?1,?2,?3,?4,?5,?6,?7,?8,?9,?10,?11,?12,?13)";

pub struct Archive {
    conn: Mutex<Connection>,
    crypto: ColumnCrypto,
    pending: Mutex<Vec<MessageSnapshot>>,
    last_flush: Mutex<Instant>,
    pub vec_available: bool,
}

impl Archive {
    pub fn open(path: &str, crypto: ColumnCrypto) -> Self {
        // The auto-extension callback fires during open(), registering vec0.
        let conn = Connection::open(path)
            .unwrap_or_else(|_| Connection::open_in_memory().expect("in-memory SQLite"));
        let _ = conn.busy_timeout(Duration::from_millis(5000));
        let _ = conn.pragma_update(None, "journal_mode", "WAL");
        let _ = conn.pragma_update(None, "synchronous", "NORMAL");
        let _ = conn.pragma_update(None, "temp_store", "MEMORY");
        let _ = conn.pragma_update(None, "foreign_keys", "ON");
        let _ = conn.pragma_update(None, "wal_autocheckpoint", 1000i32);
        let _ = conn.execute_batch(K_PRAGMAS);
        let _ = conn.execute_batch(K_CORE_TABLES);

        let vec_available = vec0_available();
        if vec_available {
            let _ = conn.execute_batch(K_VECTOR_TABLES);
        } else {
            let _ = conn.execute_batch(K_FALLBACK_TABLES);
        }

        Archive {
            conn: Mutex::new(conn),
            crypto,
            pending: Mutex::new(Vec::new()),
            last_flush: Mutex::new(Instant::now()),
            vec_available,
        }
    }

    pub fn crypto(&self) -> &ColumnCrypto {
        &self.crypto
    }

    /// Queue a row; flush when 64 rows are pending or 500 ms have elapsed.
    pub fn enqueue(&self, snap: MessageSnapshot) {
        let mut pending = self.pending.lock().unwrap_or_else(|e| e.into_inner());
        pending.push(snap);
        let time_up = self
            .last_flush
            .lock()
            .map(|t| t.elapsed() >= Duration::from_millis(500))
            .unwrap_or(false);
        let should_flush = pending.len() >= 64 || time_up;
        drop(pending);
        if should_flush {
            self.flush();
        }
    }

    /// Batched WAL persistence inside BEGIN IMMEDIATE / COMMIT.
    pub fn flush(&self) {
        let batch: Vec<MessageSnapshot> = {
            let mut pending = self.pending.lock().unwrap_or_else(|e| e.into_inner());
            std::mem::take(&mut *pending)
        };
        if batch.is_empty() {
            return;
        }
        let conn = self.conn.lock().unwrap_or_else(|e| e.into_inner());
        if conn.execute_batch("BEGIN IMMEDIATE").is_err() {
            return;
        }
        {
            let mut stmt = match conn.prepare(INSERT_DELETED_SQL) {
                Ok(s) => s,
                Err(_) => {
                    let _ = conn.execute_batch("ROLLBACK");
                    return;
                }
            };
            for s in &batch {
                let text_enc = self.crypto.encrypt(&s.text_plain);
                let entities_enc = self.crypto.encrypt(&s.entities_json);
                let meta_enc = self.crypto.encrypt(&s.media_meta_json);
                let is_ttl = if s.ttl_period > 0 { 1i64 } else { 0i64 };
                let _ = stmt.execute(params![
                    s.account_id,
                    s.peer_id,
                    s.topic_root_id,
                    s.msg_id,
                    s.sender_id,
                    s.date,
                    s.date, // deleted_at
                    is_ttl,
                    text_enc,
                    entities_enc,
                    s.reply_to_msg_id,
                    s.media_path,
                    meta_enc,
                ]);
            }
        }
        let _ = conn.execute_batch("COMMIT");
        *self.last_flush.lock().unwrap_or_else(|e| e.into_inner()) = Instant::now();
    }

    /// Pure-SQL vector fallback: rank stored embeddings by cosine similarity
    /// in Rust (used when sqlite-vec/vec0 is unavailable).
    pub fn vector_fallback_rank(
        &self,
        peer_id: PeerId,
        query: &[i8],
        top_k: usize,
    ) -> Vec<(i64, f64)> {
        let conn = self.conn.lock().unwrap_or_else(|e| e.into_inner());
        let mut stmt = match conn.prepare(
            "SELECT msg_rowid, embedding FROM spark_msg_vec_fallback WHERE peer_id = ?1",
        ) {
            Ok(s) => s,
            Err(_) => return Vec::new(),
        };
        let rows = stmt.query_map(params![peer_id], |row| {
            Ok((row.get::<_, i64>(0)?, row.get::<_, Vec<u8>>(1)?))
        });
        let mut scored = Vec::new();
        if let Ok(iter) = rows {
            for entry in iter.flatten() {
                let embedding: Vec<i8> = entry.1.into_iter().map(|b| b as i8).collect();
                scored.push((entry.0, cosine_int8(query, &embedding)));
            }
        }
        scored.sort_by(|a, b| {
            b.1.partial_cmp(&a.1).unwrap_or(std::cmp::Ordering::Equal)
        });
        scored.truncate(top_k);
        scored
    }
}

/// Cosine similarity of two int8[384] embeddings.
pub fn cosine_int8(a: &[i8], b: &[i8]) -> f64 {
    let n = a.len().min(b.len());
    let (mut dot, mut na, mut nb) = (0f64, 0f64, 0f64);
    for i in 0..n {
        let x = a[i] as f64;
        let y = b[i] as f64;
        dot += x * y;
        na += x * x;
        nb += y * y;
    }
    if na <= 0.0 || nb <= 0.0 {
        0.0
    } else {
        dot / (na.sqrt() * nb.sqrt())
    }
}

// -------------------------------------------------------------------------
// RRF fusion: score = 1/(k + r_vec) + 1/(k + r_fts), k = 60, where r_vec /
// r_fts are the 1-based ranks reported in the hit (0 = absent from that list).
// -------------------------------------------------------------------------
#[derive(Clone, Debug, Serialize, Deserialize)]
pub struct RrfHit {
    pub row_id: i64,
    pub peer_id: i64,
    pub msg_id: i64,
    pub score: f64,
    pub vector_rank: i64,
    pub lexical_rank: i64,
}

pub fn rrf_fuse_ids(vector_ids: &[i64], lexical_ids: &[i64], k: i64) -> Vec<RrfHit> {
    let kk = if k > 0 { k as f64 } else { RRF_K as f64 };
    // row_id -> (score, vector_rank, lexical_rank)
    let mut scores: HashMap<i64, (f64, i64, i64)> = HashMap::new();
    // Each list position contributes 1/(k + rank) with a 1-based rank, so the
    // best hit of a list contributes exactly 1/(k + 1) and a hit present in
    // both lists sums both terms. `rank` is the same value reported in
    // `vector_rank` / `lexical_rank`.
    for (index, &row) in vector_ids.iter().enumerate() {
        let rank = index as i64 + 1;
        let entry = scores.entry(row).or_insert((0.0, 0, 0));
        entry.0 += 1.0 / (kk + rank as f64);
        entry.1 = rank;
    }
    for (index, &row) in lexical_ids.iter().enumerate() {
        let rank = index as i64 + 1;
        let entry = scores.entry(row).or_insert((0.0, 0, 0));
        entry.0 += 1.0 / (kk + rank as f64);
        entry.2 = rank;
    }
    let mut hits: Vec<RrfHit> = scores
        .into_iter()
        .map(|(row_id, (score, vector_rank, lexical_rank))| RrfHit {
            row_id,
            peer_id: 0,
            msg_id: 0,
            score,
            vector_rank,
            lexical_rank,
        })
        .collect();
    hits.sort_by(|a, b| b.score.partial_cmp(&a.score).unwrap_or(std::cmp::Ordering::Equal));
    hits
}

// -------------------------------------------------------------------------
// Free functions consumed by the CXX / C ABI bridge.
// -------------------------------------------------------------------------
pub fn ring_put_json(snapshot_json: &str) {
    if let Some(runtime) = crate::runtime() {
        runtime.ring.put_json(snapshot_json);
    }
}

pub fn ring_take_json(peer_id: PeerId, msg_id: MsgId) -> String {
    crate::runtime().map(|runtime| runtime.ring.take_json(peer_id, msg_id))
        .unwrap_or_default()
}

// -------------------------------------------------------------------------
// Unit tests. Every test runs against its own unique temporary database and
// its own in-memory `RingStore`; the process-wide `RUNTIME` (and therefore any
// real `spark_storage.db` or the user's passcode) is never touched.
// -------------------------------------------------------------------------
#[cfg(test)]
mod tests {
    use super::*;
    use std::path::PathBuf;
    use std::sync::atomic::{AtomicU64, Ordering as AtomicOrdering};

    static TEMP_SEQ: AtomicU64 = AtomicU64::new(0);

    /// Isolated temporary database directory, removed on drop.
    struct TempDb {
        dir: PathBuf,
    }

    impl TempDb {
        fn new() -> Self {
            let mut dir = std::env::temp_dir();
            let unique = format!(
                "spark_rs_storage_test_{}_{}",
                std::process::id(),
                TEMP_SEQ.fetch_add(1, AtomicOrdering::SeqCst)
            );
            dir.push(unique);
            std::fs::create_dir_all(&dir).expect("create temp dir");
            TempDb { dir }
        }

        fn path(&self, file: &str) -> PathBuf {
            self.dir.join(file)
        }
    }

    impl Drop for TempDb {
        fn drop(&mut self) {
            let _ = std::fs::remove_dir_all(&self.dir);
        }
    }

    /// A `RingStore` plus the isolated `Archive` backing it.
    struct TestRing {
        store: RingStore,
        archive: Arc<Archive>,
        _temp: TempDb,
    }

    impl TestRing {
        fn new(archive: Arc<Archive>, temp: TempDb) -> Self {
            let store = RingStore::new(archive.clone());
            TestRing {
                store,
                archive,
                _temp: temp,
            }
        }

        /// Build a ring backed by a fresh unique on-disk database.
        fn on_disk() -> Self {
            let temp = TempDb::new();
            let db = temp.path("spark_storage.db");
            let archive = Arc::new(Archive::open(
                db.to_str().expect("temp path is valid UTF-8"),
                ColumnCrypto::from_key([0xA7; 32]),
            ));
            TestRing::new(archive, temp)
        }

        /// Build a ring backed by a pure in-memory database (WAL is a no-op for
        /// `:memory:`), so these tests never create a file at all.
        fn in_memory() -> Self {
            let temp = TempDb::new();
            let archive = Arc::new(Archive::open(":memory:", ColumnCrypto::from_key([0xA7; 32])));
            TestRing::new(archive, temp)
        }

        fn accounting(&self) -> Sample {
            self.store.sample()
        }

        /// Which `(seq, msg_id)` entries each peer actually holds right now.
        /// Tests derive expected byte totals from *their own* snapshots keyed by
        /// msg_id, never from the counters under test.
        fn stored(&self, peer: PeerId) -> Vec<(u64, MsgId)> {
            self.store.stored(peer)
        }

        /// Assert the two lock-domain invariants that must hold after every
        /// completed mutation: the global counter equals the sum of per-peer
        /// byte counters, and the strict ceilings hold unconditionally.
        fn assert_accounting_consistent(&self) {
            let sample = self.accounting();
            assert_eq!(
                sample.global_bytes, sample.peer_bytes_total,
                "global counter drifted from the sum of per-peer bytes"
            );
            assert_eq!(
                sample.live_count(),
                sample.entry_count,
                "FIFO live set and resident entries disagree"
            );
            assert!(
                sample.global_bytes <= MAX_SNAPSHOT_BYTES,
                "strict global ceiling breached: {} > {}",
                sample.global_bytes,
                MAX_SNAPSHOT_BYTES
            );
        }

        /// Expected bytes for one peer, computed from `known` (the test's own
        /// snapshots, keyed by msg_id) and the msg_ids actually resident.
        fn retained_bytes(&self, peer: PeerId, known: &[MessageSnapshot]) -> u64 {
            self.stored(peer)
                .iter()
                .map(|(_, msg)| {
                    let snap = known
                        .iter()
                        .rev()
                        .find(|s| s.peer_id == peer && s.msg_id == *msg)
                        .expect("resident msg_id must come from the test's own set");
                    snap.footprint()
                })
                .sum()
        }
    }

    #[cfg(test)]
    impl RingStore {
        /// Consistent sample: taken under the same lock every cache mutation
        /// holds, so the counter and the resident entries cannot disagree.
        fn sample(&self) -> Sample {
            let order = self.order.lock().unwrap_or_else(|e| e.into_inner());
            let mut peers = 0usize;
            let mut entries = 0usize;
            let mut peer_bytes = 0u64;
            for entry in self.by_peer.iter() {
                peers += 1;
                entries += entry.value().entries.len();
                peer_bytes += entry.value().bytes;
            }
            Sample {
                global_bytes: order.global_bytes,
                peer_bytes_total: peer_bytes,
                peer_count: peers,
                entry_count: entries,
                fifo_len: order.fifo.len(),
                live: order.live.clone(),
            }
        }

        fn stored(&self, peer: PeerId) -> Vec<(u64, MsgId)> {
            let _order = self.order.lock().unwrap_or_else(|e| e.into_inner());
            self.by_peer
                .get(&peer)
                .map(|rb| rb.entries.iter().map(|(seq, s)| (*seq, s.msg_id)).collect())
                .unwrap_or_default()
        }

        fn fifo_len(&self) -> usize {
            self.order
                .lock()
                .unwrap_or_else(|e| e.into_inner())
                .fifo
                .len()
        }

        /// Number of peer buffers currently retained in the map.
        fn peer_map_len(&self) -> usize {
            let _order = self.order.lock().unwrap_or_else(|e| e.into_inner());
            self.by_peer.len()
        }

        /// Sorted peer ids currently retained in the map.
        fn peer_map_keys(&self) -> Vec<PeerId> {
            let _order = self.order.lock().unwrap_or_else(|e| e.into_inner());
            let mut keys: Vec<PeerId> = self.by_peer.iter().map(|e| *e.key()).collect();
            keys.sort_unstable();
            keys
        }

        /// Retained `VecDeque` capacity for a peer, or `None` when its buffer
        /// has been reclaimed from the map.
        fn peer_capacity(&self, peer: PeerId) -> Option<usize> {
            let _order = self.order.lock().unwrap_or_else(|e| e.into_inner());
            self.by_peer.get(&peer).map(|rb| rb.entries.capacity())
        }

        /// Map entries whose ring holds nothing. Must always be zero: an empty
        /// buffer has no reason to stay in the map.
        fn empty_peer_entries(&self) -> usize {
            let _order = self.order.lock().unwrap_or_else(|e| e.into_inner());
            self.by_peer.iter().filter(|e| e.value().is_empty()).count()
        }
    }

    struct Sample {
        global_bytes: u64,
        peer_bytes_total: u64,
        peer_count: usize,
        entry_count: usize,
        fifo_len: usize,
        live: HashSet<u64>,
    }

    impl Sample {
        fn live_count(&self) -> usize {
            self.live.len()
        }
    }

    fn snapshot_json(
        peer: i64,
        msg: i64,
        text: &str,
        entities: &str,
        media_meta: &str,
    ) -> String {
        let snap = MessageSnapshot {
            account_id: 1,
            peer_id: peer,
            topic_root_id: 0,
            msg_id: msg,
            sender_id: 100i64.saturating_add(msg),
            date: 1_700_000_000i64.saturating_add(msg),
            ttl_period: 0,
            reply_to_msg_id: 0,
            text_plain: text.to_string(),
            entities_json: entities.to_string(),
            media_path: String::new(),
            media_meta_json: media_meta.to_string(),
        };
        serde_json::to_string(&snap).expect("snapshot serializes")
    }

    fn payload(len: usize) -> String {
        "x".repeat(len)
    }

    // ---- ring buffer capacity -------------------------------------------

    #[test]
    fn ring_buffer_caps_entries_at_the_per_peer_limit() {
        let mut ring = RingBuffer::default();
        for i in 0..(MAX_SNAPSHOTS_PER_PEER + 250) {
            let snap = MessageSnapshot {
                msg_id: i as i64 + 1,
                peer_id: 1,
                text_plain: payload(16),
                ..Default::default()
            };
            ring.push(i as u64, snap);
        }
        assert_eq!(ring.entries.len(), MAX_SNAPSHOTS_PER_PEER);
        assert_eq!(MAX_SNAPSHOTS_PER_PEER, 512);
        // The buffer retains the newest window, in insertion order.
        assert_eq!(ring.entries.front().map(|(_, s)| s.msg_id), Some(251));
        assert_eq!(
            ring.entries.back().map(|(_, s)| s.msg_id),
            Some((MAX_SNAPSHOTS_PER_PEER + 250) as i64)
        );
        // Bytes equal a recount of the entries the test itself pushed.
        let recount: u64 = (0..(MAX_SNAPSHOTS_PER_PEER + 250))
            .skip(250)
            .map(|i| MessageSnapshot {
                msg_id: i as i64 + 1,
                peer_id: 1,
                text_plain: payload(16),
                ..Default::default()
            })
            .map(|s| s.footprint())
            .sum();
        assert_eq!(ring.bytes, recount);
    }

    #[test]
    fn push_reports_exactly_the_evicted_footprint() {
        let mut ring = RingBuffer::default();
        let mut evicted_total = 0u64;
        let mut added_total = 0u64;
        for i in 0..(MAX_SNAPSHOTS_PER_PEER + 137) {
            let snap = MessageSnapshot {
                msg_id: i as i64 + 1,
                peer_id: 1,
                text_plain: payload(32 + i),
                ..Default::default()
            };
            added_total += snap.footprint();
            evicted_total += ring.push(i as u64, snap).iter().map(|(_, fp)| *fp).sum::<u64>();
        }
        assert_eq!(ring.entries.len(), MAX_SNAPSHOTS_PER_PEER);
        assert_eq!(
            ring.bytes,
            added_total - evicted_total,
            "push accounting must match what was added minus what it evicted"
        );
        // Exactly 137 pushes passed the ceiling, so exactly 137 were dropped.
        assert_eq!(
            evicted_total,
            (0..137)
                .map(|i| MessageSnapshot {
                    msg_id: i as i64 + 1,
                    peer_id: 1,
                    text_plain: payload(32 + i as usize),
                    ..Default::default()
                })
                .map(|s| s.footprint())
                .sum::<u64>()
        );
    }

    #[test]
    fn buffer_take_subtracts_exactly_one_footprint() {
        let mut ring = RingBuffer::default();
        let mut expected = 0u64;
        for i in 1..=5 {
            let snap = MessageSnapshot {
                msg_id: i,
                peer_id: 1,
                text_plain: payload(10 * i as usize),
                ..Default::default()
            };
            expected += snap.footprint();
            ring.push(i as u64, snap);
        }
        assert_eq!(ring.bytes, expected);

        let (seq, taken) = ring.take(3).expect("msg 3 present");
        assert_eq!(seq, 3, "seq doubles as the stable entry identity");
        assert_eq!(taken.msg_id, 3);
        assert_eq!(ring.entries.len(), 4);
        // Exact, constant-time subtraction: no rescan needed.
        assert_eq!(ring.bytes, expected - taken.footprint());
        assert!(ring.take(999).is_none());
        assert_eq!(ring.bytes, expected - taken.footprint());

        // remove_seq targets the entry identity, not the msg_id.
        let removed = ring.remove_seq(4).expect("seq 4 resident");
        assert_eq!(removed.msg_id, 4);
        assert_eq!(
            ring.bytes,
            expected - taken.footprint() - removed.footprint()
        );
        assert!(ring.remove_seq(4).is_none(), "already removed");
        assert_eq!(ring.entries.len(), 3);
    }
// ---- the accounting regression --------------------------------------

    #[test]
    fn per_peer_eviction_keeps_global_accounting_exact() {
        // REGRESSION: `put_json` used to add the full new footprint to the
        // global counter while the per-peer ceiling silently dropped entries,
        // so the counter grew without bound and eventually evicted healthy
        // data from other peers.
        let ring = TestRing::on_disk();
        let text = payload(2_000);
        let mut known = Vec::new();

        for i in 0..700i64 {
            let json = snapshot_json(7, i + 1, &text, "[]", "{}");
            known.push(serde_json::from_str::<MessageSnapshot>(&json).expect("round-trips"));
            ring.store.put_json(&json);
            ring.assert_accounting_consistent();
        }

        let sample = ring.accounting();
        assert_eq!(sample.peer_count, 1, "one peer ring expected");
        assert_eq!(sample.entry_count, MAX_SNAPSHOTS_PER_PEER);

        // Independent expectation: the resident msg_ids are read back from the
        // ring, and their footprints come from this test's own snapshots.
        let retained = ring.retained_bytes(7, &known);
        assert_eq!(sample.global_bytes, retained);
        assert!(retained > 0);

        // The oldest snapshots really were evicted, the newest survived.
        assert_eq!(ring.store.take_json(7, 1), "");
        assert_ne!(ring.store.take_json(7, 700), "");
        ring.assert_accounting_consistent();
    }

    #[test]
    fn eviction_of_one_peer_does_not_disturb_another_peers_accounting() {
        // The bug's most damaging symptom: a peer near its per-peer ceiling
        // inflates the global counter until an unrelated peer gets evicted.
        let ring = TestRing::on_disk();
        let text = payload(2_000);
        let small = payload(50);
        let mut known = Vec::new();

        for i in 0..MAX_SNAPSHOTS_PER_PEER as i64 + 200 {
            let json = snapshot_json(11, i + 1, &text, "[]", "{}");
            known.push(serde_json::from_str::<MessageSnapshot>(&json).expect("round-trips"));
            ring.store.put_json(&json);
        }
        for i in 0..5i64 {
            let json = snapshot_json(22, i + 1, &small, "[]", "{}");
            known.push(serde_json::from_str::<MessageSnapshot>(&json).expect("round-trips"));
            ring.store.put_json(&json);
        }

        ring.assert_accounting_consistent();
        for i in 1..=5i64 {
            assert_ne!(
                ring.store.take_json(22, i),
                "",
                "peer 22 snapshot {i} was wrongly evicted"
            );
        }
        ring.assert_accounting_consistent();
    }

    #[test]
    fn global_ceiling_evicts_oldest_first_across_peers() {
        let ring = TestRing::on_disk();
        let one_mb = payload(512 * 1024);
        let mut known = Vec::new();
        let count = 40u64;
        for i in 0..count {
            let json = snapshot_json(1_000 + i as i64, 1, &one_mb, "[]", "{}");
            known.push(serde_json::from_str::<MessageSnapshot>(&json).expect("round-trips"));
            ring.store.put_json(&json);
            ring.assert_accounting_consistent();
        }

        let sample = ring.accounting();
        assert!(sample.global_bytes <= MAX_SNAPSHOT_BYTES);
        assert_eq!(sample.global_bytes, sample.peer_bytes_total);

        // Every entry has the same footprint, so the retained count is exactly
        // what the budget allows.
        let footprint = known[0].footprint();
        let expected_entries = (MAX_SNAPSHOT_BYTES / footprint) as usize;
        assert_eq!(sample.entry_count, expected_entries);
        assert!(sample.entry_count < count as usize, "nothing was evicted");

        // The first pushes are gone, the last is present.
        assert_eq!(ring.store.take_json(1_000, 1), "");
        assert_eq!(ring.store.take_json(1_002, 1), "");
        assert_ne!(ring.store.take_json(1_000 + count as i64 - 1, 1), "");
        ring.assert_accounting_consistent();
    }

    #[test]
    fn many_large_snapshots_from_one_peer_respect_the_global_cap() {
        // The global budget is a budget, not a per-peer allowance: one peer
        // pushing ordinary snapshots far below the 512 count ceiling must still
        // be held to MAX_SNAPSHOT_BYTES.
        let ring = TestRing::in_memory();
        let text = payload(512 * 1024);
        let mut known = Vec::new();
        let pushes = 40i64;
        for i in 0..pushes {
            let json = snapshot_json(77, i + 1, &text, "[]", "{}");
            known.push(serde_json::from_str::<MessageSnapshot>(&json).expect("round-trips"));
            ring.store.put_json(&json);
            let sample = ring.accounting();
            assert!(
                sample.global_bytes <= MAX_SNAPSHOT_BYTES,
                "push {i} left the cache over budget: {} > {}",
                sample.global_bytes,
                MAX_SNAPSHOT_BYTES
            );
        }

        let sample = ring.accounting();
        // Well under the per-peer count ceiling, so the budget is what acted.
        assert_eq!(sample.peer_count, 1);
        assert!(
            sample.entry_count < MAX_SNAPSHOTS_PER_PEER,
            "the count ceiling, not the byte budget, should be doing the work"
        );
        let retained = ring.retained_bytes(77, &known);
        assert_eq!(sample.global_bytes, retained);
        assert!(retained <= MAX_SNAPSHOT_BYTES);
        // The newest push survived, the oldest did not.
        assert_eq!(ring.store.take_json(77, 1), "");
        assert_ne!(ring.store.take_json(77, pushes), "");
        ring.assert_accounting_consistent();
    }

    #[test]
    fn oversized_snapshot_is_rejected_and_preserves_existing_data() {
        // A snapshot whose own footprint exceeds the budget can never be held
        // legally, so it is refused before cache/archive admission and the
        // entries already cached are untouched.
        let ring = TestRing::on_disk();
        let small = payload(100);
        let mut known = Vec::new();
        for i in 0..4i64 {
            let json = snapshot_json(5, i + 1, &small, "[]", "{}");
            known.push(serde_json::from_str::<MessageSnapshot>(&json).expect("round-trips"));
            ring.store.put_json(&json);
        }
        let before = ring.accounting();
        let before_bytes = before.global_bytes;
        assert_eq!(before.entry_count, 4);
        assert_eq!(before_bytes, ring.retained_bytes(5, &known));

        // footprint() charges text twice, so 17 MiB of text alone is over 32 MiB.
        let huge = payload(17 * 1024 * 1024);
        let huge_json = snapshot_json(5, 99, &huge, "[]", "{}");
        let huge_snap: MessageSnapshot =
            serde_json::from_str(&huge_json).expect("round-trips");
        assert!(huge_snap.footprint() > MAX_SNAPSHOT_BYTES);
        ring.store.put_json(&huge_json);

        let after = ring.accounting();
        assert_eq!(
            after.global_bytes, before_bytes,
            "a rejected snapshot must not change the budget total"
        );
        assert_eq!(after.entry_count, 4, "prior entries must survive");
        assert!(
            after.global_bytes <= MAX_SNAPSHOT_BYTES,
            "strict ceiling breached: {}",
            after.global_bytes
        );
        assert_eq!(after.global_bytes, after.peer_bytes_total);
        // Every prior snapshot is still retrievable, and the oversized one was
        // never cached or archived.
        for i in 1..=4i64 {
            assert_ne!(ring.store.take_json(5, i), "", "prior snapshot {i} lost");
        }
        assert_eq!(ring.store.take_json(5, 99), "", "oversized entry was admitted");
        let conn = ring.archive.conn.lock().unwrap_or_else(|e| e.into_inner());
        let archived: i64 = conn
            .query_row(
                "SELECT COUNT(*) FROM spark_deleted_messages WHERE msg_id = 99",
                [],
                |row| row.get(0),
            )
            .expect("count rows");
        assert_eq!(archived, 0, "rejected snapshot reached the archive queue");
    }

    #[test]
    fn exact_budget_fit_is_accepted() {
        // Boundary: a snapshot whose footprint equals the budget is legal.
        let ring = TestRing::in_memory();
        let base = MessageSnapshot::default().footprint();
        // text is charged twice, so this many bytes are all the budget allows.
        let text_len = ((MAX_SNAPSHOT_BYTES - base) / 2) as usize;
        let json = snapshot_json(1, 1, &payload(text_len), "", "");
        let snap: MessageSnapshot = serde_json::from_str(&json).expect("round-trips");
        assert_eq!(snap.footprint(), MAX_SNAPSHOT_BYTES);
        ring.store.put_json(&json);

        let sample = ring.accounting();
        assert_eq!(sample.entry_count, 1);
        assert_eq!(sample.global_bytes, MAX_SNAPSHOT_BYTES);
        assert!(sample.global_bytes <= MAX_SNAPSHOT_BYTES);

        // One byte more is refused instead of pushing the cache over budget.
        let json = snapshot_json(1, 2, &payload(text_len + 1), "", "");
        let snap: MessageSnapshot = serde_json::from_str(&json).expect("round-trips");
        assert!(snap.footprint() > MAX_SNAPSHOT_BYTES);
        ring.store.put_json(&json);
        let after = ring.accounting();
        assert_eq!(after.entry_count, 1);
        assert_eq!(after.global_bytes, MAX_SNAPSHOT_BYTES);
        assert_ne!(ring.store.take_json(1, 1), "", "the legal entry was evicted");
    }

    #[test]
    fn repeated_ids_are_accounted_one_for_one() {
        let ring = TestRing::in_memory();
        let mut known = Vec::new();
        for i in 0..3 {
            let json = snapshot_json(3, 42, &payload(100 + i * 10), "[]", "{}");
            known.push(serde_json::from_str::<MessageSnapshot>(&json).expect("round-trips"));
            ring.store.put_json(&json);
        }
        let sample = ring.accounting();
        assert_eq!(sample.entry_count, 3, "duplicates are distinct entries");
        assert_eq!(sample.global_bytes, sample.peer_bytes_total);

        // Each take removes exactly one copy and subtracts its own footprint.
        let mut previous = sample.global_bytes;
        for i in 0..3 {
            let taken = ring.store.take_json(3, 42);
            assert_ne!(taken, "");
            let snap: MessageSnapshot = serde_json::from_str(&taken).expect("round-trips");
            let after = ring.accounting();
            assert_eq!(
                after.global_bytes,
                previous - snap.footprint(),
                "take {i} must subtract exactly the removed footprint"
            );
            assert_eq!(after.global_bytes, after.peer_bytes_total);
            previous = after.global_bytes;
        }
        assert_eq!(ring.store.take_json(3, 42), "");
        let empty = ring.accounting();
        assert_eq!(empty.global_bytes, 0, "counter must return to zero");
        assert_eq!(empty.entry_count, 0);
        assert_eq!(empty.live_count(), 0);
    }

    #[test]
    fn stale_fifo_slot_does_not_evict_a_repushed_id() {
        // REGRESSION: FIFO slots used to be keyed by (peer, msg_id), so after a
        // take + repush of the same id the stale slot evicted the *newer* entry.
        // The stable per-entry seq makes that impossible.
        let ring = TestRing::in_memory();
        ring.store.put_json(&snapshot_json(4, 7, "old body", "[]", "{}")); // seq 0
        ring.store.put_json(&snapshot_json(5, 1, "other peer", "[]", "{}")); // seq 1
        assert_ne!(ring.store.take_json(4, 7), "", "first copy must exist"); // kills seq 0
        ring.store.put_json(&snapshot_json(4, 7, "new body", "[]", "{}")); // seq 2
        ring.assert_accounting_consistent();

        // FIFO now starts with the dead seq 0, then seq 1 (peer 5), then seq 2.
        {
            let mut order = ring.store.order.lock().unwrap_or_else(|e| e.into_inner());
            assert_eq!(order.fifo.front().map(|(seq, _, _)| *seq), Some(0));
            assert!(!order.live.contains(&0), "seq 0 must be a tombstone");
            let freed = ring.store.evict_oldest(&mut order);
            assert!(freed > 0, "one live entry should have been evicted");
        }

        // The stale slot was skipped, so the unrelated older entry went and the
        // freshly re-pushed (4, 7) survived with its new body.
        assert_eq!(ring.store.take_json(5, 1), "", "older live entry survived");
        let survivor = ring.store.take_json(4, 7);
        assert_ne!(survivor, "", "the repushed entry was evicted by a stale slot");
        let parsed: MessageSnapshot = serde_json::from_str(&survivor).expect("round-trips");
        assert_eq!(parsed.text_plain, "new body");
        ring.assert_accounting_consistent();
    }

    #[test]
    fn repeated_put_take_keeps_fifo_metadata_bounded() {
        // Tombstones must be reclaimed, otherwise repeated put/take grows the
        // FIFO without bound even though the cache stays tiny.
        let ring = TestRing::in_memory();
        let json = snapshot_json(8, 1, "cycle", "[]", "{}");
        let mut peak = 0usize;
        for _ in 0..20_000 {
            ring.store.put_json(&json);
            assert_ne!(ring.store.take_json(8, 1), "");
            peak = peak.max(ring.store.fifo_len());
        }
        let sample = ring.accounting();
        assert_eq!(sample.entry_count, 0);
        assert_eq!(sample.live_count(), 0);
        assert_eq!(sample.global_bytes, 0);
        // Bounded by 2*live + slack (see OrderState::compact), not by 20_000.
        assert!(
            peak <= 2 * 1 + 1024 + 2,
            "FIFO metadata grew unbounded: peak {peak}"
        );

        // Same guarantee under per-peer overflow churn.
        for i in 0..3_000i64 {
            ring.store
                .put_json(&snapshot_json(9, i % 700, &payload(8), "[]", "{}"));
        }
        ring.assert_accounting_consistent();
        let sample = ring.accounting();
        assert!(sample.entry_count <= MAX_SNAPSHOTS_PER_PEER);
        assert!(
            sample.fifo_len <= 2 * sample.live_count() + 1024 + 2,
            "FIFO metadata outgrew the live set: fifo={} live={}",
            sample.fifo_len,
            sample.live_count()
        );
    }

    #[test]
    fn concurrent_put_take_and_per_peer_eviction_stay_bounded() {
        use std::sync::Barrier;

        const THREADS: usize = 6;
        const OPS: i64 = 220;
        let ring = Arc::new(TestRing::in_memory());
        let barrier = Arc::new(Barrier::new(THREADS));

        let mut handles = Vec::new();
        for t in 0..THREADS {
            let ring = Arc::clone(&ring);
            let barrier = Arc::clone(&barrier);
            handles.push(std::thread::spawn(move || {
                let peer = (t % 3) as i64 + 1;
                let text = payload(6_000);
                barrier.wait();
                for op in 0..OPS {
                    let msg = t as i64 * 10_000 + op;
                    ring.store.put_json(&snapshot_json(peer, msg, &text, "[]", "{}"));
                    if op % 3 == 0 {
                        ring.store.take_json(peer, msg);
                    }
                    if op % 17 == 0 {
                        ring.store.take_json(peer, t as i64 * 10_000);
                    }
                }
            }));
        }
        for handle in handles {
            handle.join().expect("worker thread must not panic");
        }

        // Everything that must hold after arbitrary interleavings.
        let sample = ring.accounting();
        assert!(sample.peer_count <= 3, "unexpected peer rings");
        assert!(
            sample.global_bytes <= MAX_SNAPSHOT_BYTES,
            "strict ceiling breached under concurrency: {} > {}",
            sample.global_bytes,
            MAX_SNAPSHOT_BYTES
        );
        assert_eq!(
            sample.global_bytes, sample.peer_bytes_total,
            "global and per-peer accounting diverged under concurrency"
        );
        assert_eq!(
            sample.live_count(),
            sample.entry_count,
            "FIFO live set disagrees with resident entries"
        );
        for peer in 1..=3i64 {
            let entries = ring.store.stored(peer).len();
            assert!(
                entries <= MAX_SNAPSHOTS_PER_PEER,
                "peer {peer} exceeds the per-peer ceiling: {entries}"
            );
        }
        assert!(
            sample.fifo_len <= 2 * sample.live_count() + 1024 + 2,
            "FIFO metadata outgrew the live set under concurrency"
        );
    }

    // ---- empty-peer reclamation / sparse buffer bounding ----------------

    #[test]
    fn many_distinct_peers_then_takes_reclaim_the_map_entries() {
        // A bounded snapshot counter must not sit on top of an unbounded peer
        // map: every peer emptied by `take_json` has to leave the map.
        // Peer ids start at 1 - 0 is not a valid peer id.
        let ring = TestRing::in_memory();
        const PEERS: i64 = 300;
        for peer in 1..=PEERS {
            ring.store
                .put_json(&snapshot_json(peer, 1, &payload(64), "[]", "{}"));
        }
        assert_eq!(ring.store.peer_map_len(), PEERS as usize);
        assert_eq!(ring.store.empty_peer_entries(), 0);

        // Draining half the peers must halve the map.
        for peer in 1..=PEERS / 2 {
            assert_ne!(ring.store.take_json(peer, 1), "", "peer {peer} must have data");
        }
        assert_eq!(ring.store.peer_map_len(), (PEERS / 2) as usize);
        assert_eq!(
            ring.store.peer_map_keys(),
            (PEERS / 2 + 1..=PEERS).collect::<Vec<_>>(),
            "the map must track exactly the live peers"
        );

        // Draining the rest must empty it completely.
        for peer in PEERS / 2 + 1..=PEERS {
            assert_ne!(ring.store.take_json(peer, 1), "", "peer {peer} must have data");
        }
        assert_eq!(ring.store.peer_map_len(), 0, "empty peers were retained");
        assert_eq!(ring.store.empty_peer_entries(), 0);
        ring.assert_accounting_consistent();

        // Taken peers are gone, and a reinsert works from scratch.
        assert_eq!(ring.store.take_json(1, 1), "");
        assert_eq!(ring.store.peer_capacity(1), None);
        ring.store.put_json(&snapshot_json(1, 2, &payload(64), "[]", "{}"));
        assert_eq!(ring.store.peer_map_len(), 1);
        assert_eq!(ring.store.stored(1).len(), 1);
        ring.assert_accounting_consistent();
    }

    #[test]
    fn global_eviction_reclaims_a_fully_drained_peer() {
        // The oldest peer is drained entirely by the global budget; its map
        // entry must not survive the eviction that emptied it.
        let ring = TestRing::in_memory();
        let small = payload(16);
        let large = payload(512 * 1024);
        // Oldest first: this peer is the first victim of the budget.
        ring.store
            .put_json(&snapshot_json(1, 1, &small, "[]", "{}"));
        assert_eq!(ring.store.peer_map_len(), 1);

        // Push enough large snapshots to force the global ceiling to evict.
        let mut pushed = 0i64;
        for i in 0..40i64 {
            ring.store
                .put_json(&snapshot_json(2, i + 1, &large, "[]", "{}"));
            pushed += 1;
            if ring.accounting().global_bytes >= MAX_SNAPSHOT_BYTES / 2 {
                break;
            }
        }
        assert!(pushed > 0);
        // Keep going until an eviction has certainly happened.
        for i in 0..40i64 {
            ring.store
                .put_json(&snapshot_json(2, 1_000 + i, &large, "[]", "{}"));
        }

        let sample = ring.accounting();
        assert!(sample.global_bytes <= MAX_SNAPSHOT_BYTES);
        assert_eq!(sample.global_bytes, sample.peer_bytes_total);
        // Peer 1 was the oldest and is now fully drained and reclaimed.
        assert_eq!(ring.store.take_json(1, 1), "", "peer 1 should be evicted");
        assert_eq!(
            ring.store.peer_capacity(1),
            None,
            "the drained peer's buffer and its allocation were retained"
        );
        assert_eq!(ring.store.empty_peer_entries(), 0);
        assert_eq!(ring.store.peer_map_keys(), vec![2]);
        assert!(ring.store.stored(2).len() > 0, "peer 2 should still hold data");
        ring.assert_accounting_consistent();
    }

    #[test]
    fn repeated_fill_drain_reuse_bounds_retained_capacity() {
        // A peer that once held a deep buffer must not pin that allocation once
        // drained, and must be reusable afterwards.
        let ring = TestRing::in_memory();
        let text = payload(256);
        let fill = MAX_SNAPSHOTS_PER_PEER as i64;

        for cycle in 0..3 {
            for i in 0..fill {
                ring.store
                    .put_json(&snapshot_json(5, i + 1, &text, "[]", "{}"));
            }
            let capacity = ring.store.peer_capacity(5).expect("peer 5 is resident");
            assert_eq!(ring.store.stored(5).len(), MAX_SNAPSHOTS_PER_PEER);
            assert!(
                capacity >= MAX_SNAPSHOTS_PER_PEER,
                "cycle {cycle}: capacity {capacity} should cover the fill"
            );

            // Drain to a single entry: the retained capacity must fall back to
            // being proportional to what is left (4*len + slack).
            for i in 0..(fill - 1) {
                assert_ne!(ring.store.take_json(5, i + 1), "");
                let len = ring.store.stored(5).len();
                let capacity = ring.store.peer_capacity(5).expect("still resident");
                assert!(
                    capacity <= 4 * len + 64,
                    "cycle {cycle}: {capacity} capacity retained for {len} entries"
                );
            }
            // Exactly one entry remains, so the retained capacity must be small.
            let last = ring.store.peer_capacity(5).expect("one entry is resident");
            assert!(
                last <= 4 + 64,
                "cycle {cycle}: {last} capacity retained for a single entry"
            );

            // Draining the last entry removes the buffer entirely.
            assert_ne!(ring.store.take_json(5, fill), "");
            assert_eq!(
                ring.store.peer_capacity(5),
                None,
                "cycle {cycle}: the emptied peer kept its allocation"
            );
            assert_eq!(ring.store.peer_map_len(), 0);
            ring.assert_accounting_consistent();
        }

        // Sparse retention is bounded even without ever reaching empty.
        for i in 0..fill {
            ring.store
                .put_json(&snapshot_json(6, i + 1, &text, "[]", "{}"));
        }
        let peak = ring.store.peer_capacity(6).expect("peer 6 resident");
        for i in 1..=(fill - 4) {
            assert_ne!(ring.store.take_json(6, i), "");
        }
        let len = ring.store.stored(6).len();
        let retained = ring.store.peer_capacity(6).expect("peer 6 resident");
        assert_eq!(len, 4);
        assert!(
            retained <= 4 * len + 64,
            "sparse buffer retention unbounded: capacity {retained} for {len} entries (peak {peak})"
        );
        ring.assert_accounting_consistent();
    }

    #[test]
    fn post_cleanup_cardinality_and_fifo_invariants_hold() {
        // Mixed workload: per-peer overflow, full drains, reinserts and global
        // eviction, then check the surviving invariants on the real map.
        let ring = TestRing::in_memory();
        let text = payload(400);

        for peer in 1..=12i64 {
            for i in 0..(MAX_SNAPSHOTS_PER_PEER as i64 + 3) {
                ring.store
                    .put_json(&snapshot_json(peer, i + 1, &text, "[]", "{}"));
            }
        }
        // Fully drain peers 1..=5, partially drain 6..=8, leave 9..=12 alone.
        for peer in 1..=5i64 {
            for i in 0..(MAX_SNAPSHOTS_PER_PEER as i64 + 3) {
                ring.store.take_json(peer, i + 1);
            }
        }
        for peer in 6..=8i64 {
            for i in 1..100i64 {
                ring.store.take_json(peer, i);
            }
        }
        // Reinsert into a drained peer to prove the map is reusable.
        ring.store
            .put_json(&snapshot_json(1, 9_000, &text, "[]", "{}"));

        let sample = ring.accounting();
        assert_eq!(sample.global_bytes, sample.peer_bytes_total);
        assert_eq!(sample.live_count(), sample.entry_count);
        assert!(sample.global_bytes <= MAX_SNAPSHOT_BYTES);

        // No empty buffer may sit in the map, and the map size must equal the
        // number of peers that actually hold entries.
        assert_eq!(
            ring.store.empty_peer_entries(),
            0,
            "an emptied peer buffer was retained in the map"
        );
        let expected_peers: Vec<PeerId> = (1..=12)
            .filter(|peer| !ring.store.stored(*peer).is_empty())
            .collect();
        assert_eq!(ring.store.peer_map_keys(), expected_peers);
        assert_eq!(ring.store.peer_map_len(), expected_peers.len());
        assert!(expected_peers.contains(&1), "the reinserted peer must be present");
        assert!(!expected_peers.contains(&2), "drained peer 2 must be gone");
        assert_eq!(
            expected_peers,
            vec![1, 6, 7, 8, 9, 10, 11, 12],
            "exactly the surviving peers should remain in the map"
        );

        // FIFO metadata stays bounded by the live set.
        assert!(
            sample.fifo_len <= 2 * sample.live_count() + 1024 + 2,
            "FIFO metadata outgrew the live set: fifo={} live={}",
            sample.fifo_len,
            sample.live_count()
        );
        // Every live seq belongs to a resident entry and vice versa.
        assert_eq!(sample.live_count(), sample.entry_count);
        ring.assert_accounting_consistent();
    }

    #[test]
    fn take_after_per_peer_eviction_returns_empty() {
        let ring = TestRing::in_memory();
        for i in 0..(MAX_SNAPSHOTS_PER_PEER as i64 + 1) {
            ring.store
                .put_json(&snapshot_json(9, i + 1, &payload(20), "[]", "{}"));
        }
        let sample = ring.accounting();
        assert_eq!(sample.entry_count, MAX_SNAPSHOTS_PER_PEER);
        assert_eq!(sample.global_bytes, sample.peer_bytes_total);
        assert_eq!(ring.store.take_json(9, 1), "");
        ring.store
            .put_json(&snapshot_json(9, 10_000, &payload(20), "[]", "{}"));
        ring.assert_accounting_consistent();
        assert_ne!(ring.store.take_json(9, 10_000), "");
        ring.assert_accounting_consistent();
    }

    // ---- put_json input handling ----------------------------------------

    #[test]
    fn malformed_or_invalid_json_never_changes_accounting() {
        let ring = TestRing::on_disk();
        for bad in [
            "",
            "not json",
            "{}",
            "[]",
            "null",
            "{\"peerId\":1,\"msgId\":0,\"textPlain\":\"missing msg id\"}",
            "{\"peerId\":0,\"msgId\":5,\"textPlain\":\"missing peer id\"}",
            "{\"peerId\":1,\"msgId\":5,\"textPlain\":\"trailing\",}",
        ] {
            ring.store.put_json(bad);
        }
        let accounting = ring.accounting();
        assert_eq!(accounting.global_bytes, 0, "rejected input must not be counted");
        assert_eq!(accounting.peer_count, 0);
        assert_eq!(accounting.entry_count, 0);
    }

    #[test]
    fn missing_optional_fields_default_and_still_validate() {
        let ring = TestRing::in_memory();
        // Only the two identity fields are required; everything else defaults.
        ring.store.put_json("{\"peerId\":5,\"msgId\":9}");
        let accounting = ring.accounting();
        assert_eq!(accounting.peer_count, 1);
        assert_eq!(accounting.entry_count, 1);
        let minimal = MessageSnapshot {
            peer_id: 5,
            msg_id: 9,
            ..Default::default()
        };
        assert_eq!(accounting.global_bytes, minimal.footprint());
        let taken = ring.store.take_json(5, 9);
        assert_ne!(taken, "");
        let parsed: MessageSnapshot = serde_json::from_str(&taken).expect("round-trips");
        // Compare field-by-field via JSON to avoid adding a public trait impl
        // to the wire-facing struct.
        let a: serde_json::Value = serde_json::from_str(&taken).expect("valid JSON");
        let b = serde_json::to_value(&minimal).expect("serializes");
        assert_eq!(a, b);
        assert_eq!(parsed.peer_id, 5);
        assert_eq!(parsed.msg_id, 9);
    }

    #[test]
    fn take_for_unknown_peer_or_message_is_empty() {
        let ring = TestRing::in_memory();
        ring.store.put_json(&snapshot_json(1, 1, "hi", "[]", "{}"));
        assert_eq!(ring.store.take_json(999, 1), "");
        assert_eq!(ring.store.take_json(1, 999), "");
        assert_eq!(ring.store.take_json(-5, -5), "");
        ring.assert_accounting_consistent();
        assert_eq!(ring.accounting().entry_count, 1);
    }

    #[test]
    fn negative_and_large_ids_are_supported() {
        let ring = TestRing::in_memory();
        ring.store
            .put_json(&snapshot_json(-1_000_000_007, i64::MAX, "x", "[]", "{}"));
        let accounting = ring.accounting();
        assert_eq!(accounting.peer_count, 1);
        assert_eq!(accounting.entry_count, 1);
        assert_eq!(ring.store.stored(-1_000_000_007).len(), 1);
        assert_ne!(ring.store.take_json(-1_000_000_007, i64::MAX), "");
        let after = ring.accounting();
        assert_eq!(after.global_bytes, 0);
        assert_eq!(after.live_count(), 0);
    }

    // ---- WAL persistence (isolated temp DB) -----------------------------

    #[test]
    fn flushed_rows_land_in_the_isolated_database_only() {
        let ring = TestRing::on_disk();
        ring.store.put_json(&snapshot_json(77, 1, "secret text", "[]", "{}"));
        ring.archive.flush();
        {
            let conn = ring.archive.conn.lock().unwrap_or_else(|e| e.into_inner());
            let count: i64 = conn
                .query_row("SELECT COUNT(*) FROM spark_deleted_messages", [], |row| row.get(0))
                .expect("count rows");
            assert_eq!(count, 1);
            // Sensitive columns are stored encrypted, not in plaintext.
            let stored: String = conn
                .query_row("SELECT text_plain FROM spark_deleted_messages", [], |row| {
                    row.get(0)
                })
                .expect("read text_plain");
            assert_ne!(stored, "secret text");
            assert_eq!(
                ring.archive.crypto().decrypt(&stored).as_deref(),
                Some("secret text")
            );
        }
    }

    #[test]
    fn queue_flushes_at_the_documented_row_threshold() {
        let ring = TestRing::on_disk();
        for i in 0..64i64 {
            ring.store.put_json(&snapshot_json(88, i + 1, "x", "[]", "{}"));
        }
        // 64 queued rows trip the batch flush.
        let conn = ring.archive.conn.lock().unwrap_or_else(|e| e.into_inner());
        let count: i64 = conn
            .query_row("SELECT COUNT(*) FROM spark_deleted_messages", [], |row| row.get(0))
            .expect("count rows");
        assert_eq!(count, 64);
    }

    #[test]
    fn core_schema_tables_exist_in_the_isolated_database() {
        let ring = TestRing::on_disk();
        let conn = ring.archive.conn.lock().unwrap_or_else(|e| e.into_inner());
        for table in K_TABLE_NAMES {
            let found: i64 = conn
                .query_row(
                    "SELECT COUNT(*) FROM sqlite_master WHERE name = ?1",
                    params![table],
                    |row| row.get(0),
                )
                .expect("query sqlite_master");
            // spark_msg_vec / spark_msg_fts fall back when sqlite-vec is absent.
            if table == "spark_msg_vec" && !ring.archive.vec_available {
                assert_eq!(found, 0, "{table} should be the fallback path");
                continue;
            }
            assert_eq!(found, 1, "missing table {table}");
        }
        let fallback: i64 = conn
            .query_row(
                "SELECT COUNT(*) FROM sqlite_master WHERE name = 'spark_msg_vec_fallback'",
                [],
                |row| row.get(0),
            )
            .expect("query sqlite_master");
        assert_eq!(fallback, if ring.archive.vec_available { 0 } else { 1 });
    }

    #[test]
    fn invalid_snapshot_is_never_persisted() {
        let ring = TestRing::on_disk();
        ring.store.put_json("{\"peerId\":0,\"msgId\":0}");
        ring.store.put_json("garbage");
        ring.archive.flush();
        let conn = ring.archive.conn.lock().unwrap_or_else(|e| e.into_inner());
        let count: i64 = conn
            .query_row("SELECT COUNT(*) FROM spark_deleted_messages", [], |row| row.get(0))
            .expect("count rows");
        assert_eq!(count, 0);
    }

    // ---- column crypto ---------------------------------------------------

    #[test]
    fn column_crypto_round_trips_and_detects_tampering() {
        let crypto = ColumnCrypto::from_key([0xA7; 32]);
        for plaintext in ["", "a", "message with 'quotes' and \\slashes\\", "Юникод 你好 🎉"] {
            let blob = crypto.encrypt(plaintext);
            assert_ne!(blob, plaintext, "ciphertext must differ from plaintext");
            assert_eq!(crypto.decrypt(&blob).as_deref(), Some(plaintext));
            // A fresh nonce per call means encryptions differ.
            let again = crypto.encrypt(plaintext);
            assert_ne!(blob, again, "nonce reuse detected");
            assert_eq!(crypto.decrypt(&again).as_deref(), Some(plaintext));
        }
        assert_eq!(crypto.decrypt("not base64!!"), None);
        assert_eq!(crypto.decrypt(""), None);
        let mut blob = crypto.encrypt("tamper me").into_bytes();
        let last = blob.len() - 1;
        blob[last] = if blob[last] == b'A' { b'B' } else { b'A' };
        let tampered = String::from_utf8(blob).expect("ascii");
        assert_eq!(crypto.decrypt(&tampered), None, "GCM must reject tampering");
    }

    // ---- cosine / vector fallback ---------------------------------------

    #[test]
    fn cosine_int8_bounds_and_degenerate_cases() {
        let a: Vec<i8> = vec![1, 2, 3];
        assert!((cosine_int8(&a, &a) - 1.0).abs() < 1e-12);
        let b: Vec<i8> = vec![-1, -2, -3];
        assert!((cosine_int8(&a, &b) + 1.0).abs() < 1e-12);
        let zero = vec![0i8; 3];
        assert_eq!(cosine_int8(&a, &zero), 0.0);
        assert_eq!(cosine_int8(&zero, &zero), 0.0);
        assert_eq!(cosine_int8(&[], &[]), 0.0);
        // Mismatched lengths compare over the common prefix.
        assert!((cosine_int8(&a, &[1, 2]) - 1.0).abs() < 1e-12);
        // Orthogonal vectors.
        assert_eq!(cosine_int8(&[1, 0], &[0, 1]), 0.0);
    }

    #[test]
    fn embedding_byte_round_trip_matches_the_c_abi_cast() {
        // The C ABI ships int8[384] as Vec<u8> by bit-preserving cast; sign
        // information must survive.
        let embedding: Vec<i8> = (-127..=127).cycle().take(384).collect();
        let bytes: Vec<u8> = embedding.iter().map(|&b| b as u8).collect();
        assert_eq!(bytes.len(), 384);
        let restored: Vec<i8> = bytes.iter().map(|&b| b as i8).collect();
        assert_eq!(restored, embedding);
        assert_eq!(bytes[0], 129, "-127 must map to 0x81");
    }

    // ---- RRF fusion, k = 60 ---------------------------------------------

    #[test]
    fn rrf_scores_follow_one_over_k_plus_one_based_rank() {
        let hits = rrf_fuse_ids(&[10, 20, 30], &[30, 40, 10], RRF_K);
        let by_id = |id: i64| hits.iter().find(|h| h.row_id == id).expect("row present");

        // k = 60, 1-based ranks: rank 1 -> 1/61, rank 2 -> 1/62, rank 3 -> 1/63.
        // The reported rank and the score must be mutually consistent: the
        // score of an id present in both lists is exactly the sum of the two
        // 1/(k + rank) terms.
        assert_eq!(RRF_K, 60);
        for hit in &hits {
            let mut expected = 0.0;
            if hit.vector_rank > 0 {
                expected += 1.0 / (60.0 + hit.vector_rank as f64);
            }
            if hit.lexical_rank > 0 {
                expected += 1.0 / (60.0 + hit.lexical_rank as f64);
            }
            assert!(
                (hit.score - expected).abs() < 1e-12,
                "row {} score {} != ranks ({}, {}) -> {expected}",
                hit.row_id,
                hit.score,
                hit.vector_rank,
                hit.lexical_rank
            );
        }
        assert!((by_id(10).score - (1.0 / 61.0 + 1.0 / 63.0)).abs() < 1e-12);
        assert!((by_id(20).score - (1.0 / 62.0)).abs() < 1e-12);
        assert!((by_id(30).score - (1.0 / 63.0 + 1.0 / 61.0)).abs() < 1e-12);
        assert!((by_id(40).score - (1.0 / 62.0)).abs() < 1e-12);

        // Rank fields are 1-based and 0 means "absent from that list".
        assert_eq!((by_id(10).vector_rank, by_id(10).lexical_rank), (1, 3));
        assert_eq!((by_id(20).vector_rank, by_id(20).lexical_rank), (2, 0));
        assert_eq!((by_id(30).vector_rank, by_id(30).lexical_rank), (3, 1));
        assert_eq!((by_id(40).vector_rank, by_id(40).lexical_rank), (0, 2));
    }

    #[test]
    fn rrf_top_of_list_contributes_exactly_one_over_k_plus_one() {
        let hits = rrf_fuse_ids(&[1], &[], RRF_K);
        assert_eq!(hits[0].vector_rank, 1);
        assert!((hits[0].score - 1.0 / 61.0).abs() < 1e-15);
        // A shorter list ranks higher than a longer one for the same id.
        let short = rrf_fuse_ids(&[7], &[], RRF_K)[0].score;
        let long = rrf_fuse_ids(&[8, 9, 10, 7], &[], RRF_K)
            .into_iter()
            .find(|h| h.row_id == 7)
            .expect("row 7")
            .score;
        assert!(short > long, "rank 1 must outscore rank 4");
    }

    #[test]
    fn rrf_ranks_overlap_above_single_list_hits_and_is_sorted() {
        let hits = rrf_fuse_ids(&[1, 2, 3], &[1, 4], RRF_K);
        assert_eq!(hits.len(), 4, "overlapping ids fuse into one hit");
        // The id present in both lists wins; ties break by descending score.
        assert_eq!(hits[0].row_id, 1);
        for pair in hits.windows(2) {
            assert!(
                pair[0].score >= pair[1].score,
                "hits must be sorted by descending score"
            );
        }
    }

    #[test]
    fn rrf_duplicate_ids_accumulate_one_contribution_per_occurrence() {
        // A duplicate id in one list is a real occurrence: each position adds
        // its own 1/(k + rank) term.
        let hits = rrf_fuse_ids(&[7, 7], &[], RRF_K);
        assert_eq!(hits.len(), 1);
        let expected = 1.0 / 61.0 + 1.0 / 62.0;
        assert!((hits[0].score - expected).abs() < 1e-12);
        // The recorded rank is the last (worst) occurrence of that id.
        assert_eq!(hits[0].vector_rank, 2);
        assert_eq!(hits[0].lexical_rank, 0);
    }

    #[test]
    fn rrf_empty_inputs_produce_no_hits() {
        assert!(rrf_fuse_ids(&[], &[], RRF_K).is_empty());
        let only_vec = rrf_fuse_ids(&[1], &[], RRF_K);
        assert_eq!(only_vec.len(), 1);
        assert!((only_vec[0].score - 1.0 / 61.0).abs() < 1e-15);
        assert_eq!(only_vec[0].vector_rank, 1);
        assert_eq!(only_vec[0].lexical_rank, 0);
        let only_lex = rrf_fuse_ids(&[], &[1], RRF_K);
        assert_eq!(only_lex.len(), 1);
        assert!((only_lex[0].score - 1.0 / 61.0).abs() < 1e-15);
        assert_eq!(only_lex[0].vector_rank, 0);
        assert_eq!(only_lex[0].lexical_rank, 1);
    }

    #[test]
    fn rrf_non_positive_k_falls_back_to_the_constant() {
        let a = rrf_fuse_ids(&[1, 2], &[2], RRF_K);
        for k in [0i64, -1, i64::MIN] {
            let b = rrf_fuse_ids(&[1, 2], &[2], k);
            assert_eq!(a.len(), b.len());
            for (x, y) in a.iter().zip(b.iter()) {
                assert_eq!(x.row_id, y.row_id);
                assert!(
                    (x.score - y.score).abs() < 1e-15,
                    "k={k} must fall back to RRF_K"
                );
            }
        }
        // A positive k is honoured exactly: rank 1 -> 1/(k + 1).
        let wide = rrf_fuse_ids(&[1], &[], 1_000);
        assert!((wide[0].score - 1.0 / 1_001.0).abs() < 1e-15);
        let small = rrf_fuse_ids(&[1], &[], 1);
        assert!((small[0].score - 0.5).abs() < 1e-15);
    }

    #[test]
    fn rrf_rank_ordering_is_stable_across_permutations() {
        // Score of an id is a function of its (list, position) memberships only,
        // so reordering an input list changes the ranks - and therefore the
        // scores - of the ids in it, while ids absent from a list keep theirs.
        let base = rrf_fuse_ids(&[1, 2, 3], &[3, 1], RRF_K);
        let score_of = |hits: &[RrfHit], id: i64| {
            hits.iter().find(|h| h.row_id == id).map(|h| h.score).unwrap_or(0.0)
        };
        // Id 2 appears only in the vector list, at rank 2.
        assert!((score_of(&base, 2) - 1.0 / 62.0).abs() < 1e-12);
        let reordered = rrf_fuse_ids(&[3, 2, 1], &[3, 1], RRF_K);
        // Same membership, different vector positions: id 2 moves rank 2 -> 2
        // is unchanged here, but id 1 moves rank 1 -> 3 and id 3 rank 3 -> 1.
        assert!((score_of(&reordered, 1) - (1.0 / 63.0 + 1.0 / 62.0)).abs() < 1e-12);
        assert!((score_of(&reordered, 3) - (1.0 / 61.0 + 1.0 / 61.0)).abs() < 1e-12);
        // A genuinely reordered list really does change the score.
        assert_ne!(score_of(&base, 1), score_of(&reordered, 1));
        assert!((score_of(&base, 1) - (1.0 / 61.0 + 1.0 / 62.0)).abs() < 1e-12);
    }

    #[test]
    fn rrf_hit_carries_the_contract_fields() {
        let hits = rrf_fuse_ids(&[5, 6], &[6], RRF_K);
        assert_eq!(hits.len(), 2);
        let six = hits.iter().find(|h| h.row_id == 6).expect("row 6");
        assert_eq!(six.peer_id, 0, "peer id is filled in by the caller");
        assert_eq!(six.msg_id, 0, "msg id is filled in by the caller");
        assert!(six.score > 0.0);
        // Serialisation shape for the CXX bridge.
        let json = serde_json::to_string(six).expect("serializes");
        let parsed: serde_json::Value = serde_json::from_str(&json).expect("valid JSON");
        for key in ["row_id", "peer_id", "msg_id", "score", "vector_rank", "lexical_rank"] {
            assert!(parsed.get(key).is_some(), "missing field {key}");
        }
    }

    // ---- schema / constant contract --------------------------------------

    #[test]
    fn ring_limits_match_the_declared_contract() {
        // Guard rails: these three numbers are contract values shared with the
        // C++ side (spark_types.h), so a silent change is a build-time break.
        assert_eq!(MAX_SNAPSHOTS_PER_PEER, 512);
        assert_eq!(MAX_SNAPSHOT_BYTES, 32 * 1024 * 1024);
        assert_eq!(RRF_K, 60);
        assert_eq!(crate::EMBED_DIM, 384);
    }

    #[test]
    fn snapshot_footprint_matches_its_documented_estimate() {
        // footprint = base struct + 2*text + entities + 2*media_path + media_meta
        let empty = MessageSnapshot::default();
        let base = std::mem::size_of::<MessageSnapshot>() as u64;
        assert_eq!(empty.footprint(), base);

        let shape = |text: &str, entities: &str, media: &str, meta: &str| MessageSnapshot {
            text_plain: text.to_string(),
            entities_json: entities.to_string(),
            media_path: media.to_string(),
            media_meta_json: meta.to_string(),
            ..Default::default()
        };

        let a = shape("abcd", "[]", "p", "{}");
        assert_eq!(a.footprint(), base + 4 * 2 + 2 + 1 * 2 + 2);

        // Text is charged double: going from 2 to 4 chars adds 2*2 = 4 bytes.
        assert_eq!(shape("ab", "[]", "p", "{}").footprint(), base + 2 * 2 + 2 + 2 + 2);
        assert_eq!(a.footprint() - shape("ab", "[]", "p", "{}").footprint(), 2 * 2);
        // entities_json is charged once: "[]" (2) -> "[]xx" (4) adds 2.
        assert_eq!(shape("abcd", "[]xx", "p", "{}").footprint(), a.footprint() + 2);
        // media_meta_json is charged once too.
        assert_eq!(shape("abcd", "[]", "p", "{}xx").footprint(), a.footprint() + 2);
        // media_path is charged double: 1 -> 5 chars adds 2*4 = 8.
        assert_eq!(shape("abcd", "[]", "pqrst", "{}").footprint(), a.footprint() + 4 * 2);
    }

    #[test]
    fn vec_fallback_rank_handles_an_empty_table() {
        let ring = TestRing::in_memory();
        let query = vec![1i8; 384];
        assert!(ring.archive.vector_fallback_rank(1, &query, 5).is_empty());
        assert!(ring.archive.vector_fallback_rank(1, &[], 5).is_empty());
    }
}

