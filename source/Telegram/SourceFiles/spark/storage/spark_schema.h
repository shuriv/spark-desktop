// Spark Desktop - spark_storage.db schema (DDL).
//
// Every Spark-specific bit of state lives here. No TL-schema/mtproto flags are
// ever repurposed: the wire protocol is byte-for-byte upstream tdesktop.
#pragma once

#include <string_view>

namespace Spark::Schema {

inline constexpr std::string_view kPragmas = R"sql(
PRAGMA journal_mode = WAL;
PRAGMA synchronous = NORMAL;
PRAGMA temp_store = MEMORY;
PRAGMA foreign_keys = ON;
PRAGMA busy_timeout = 5000;
PRAGMA wal_autocheckpoint = 1000;
)sql";

inline constexpr std::string_view kCoreTables = R"sql(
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

-- Persists the Argon2id salt / AES-256-GCM nonce material for the encrypted
-- archive. The key itself is always derived at runtime from Core::PasscodeLock.
CREATE TABLE IF NOT EXISTS spark_archive_meta (
    meta_key TEXT PRIMARY KEY,
    meta_value BLOB NOT NULL
);

-- Stable rowid space shared by the vec0 vector table and the FTS5 table.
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
)sql";

inline constexpr std::string_view kLexicalTables = R"sql(
CREATE VIRTUAL TABLE IF NOT EXISTS spark_msg_fts USING fts5(
    text_plain,
    peer_id UNINDEXED,
    msg_id UNINDEXED,
    tokenize='trigram'
);
)sql";

// Registered only after sqlite3_vec_init() has been installed via
// sqlite3_auto_extension(). Kept separate so a build without sqlite-vec can
// still open the core archive successfully.
inline constexpr std::string_view kVectorTables = R"sql(
CREATE VIRTUAL TABLE IF NOT EXISTS spark_msg_vec_accounts USING vec0(
    msg_rowid INTEGER PRIMARY KEY,
    account_id INTEGER PARTITION KEY,
    peer_id INTEGER PARTITION KEY,
    embedding int8[384] distance_metric=cosine
);
)sql";

inline constexpr std::string_view kTableNames[] = {
	"spark_deleted_messages",
	"spark_edited_revisions",
	"spark_read_state",
	"spark_story_reads",
	"spark_plugin_settings",
	"spark_archive_meta",
	"spark_msg_index",
	"spark_msg_vec",
	"spark_msg_vec_accounts",
	"spark_msg_fts",
};

} // namespace Spark::Schema
