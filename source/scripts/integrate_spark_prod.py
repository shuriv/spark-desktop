#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""Spark Desktop - deterministic anchor-based production integrator.

Replaces the brittle .patch files from Phases 1-4. Instead of relying on fixed
line numbers, every edit is anchored to a real upstream symbol and wrapped in
an idempotent marker pair:

    // Spark BEGIN: <hook-id>
    ...
    // Spark END: <hook-id>

Running the script twice produces byte-identical files. `--verify` only checks
that all hooks are present and unique and never writes anything.

Pinned upstream: telegramdesktop/tdesktop v7.4.1 (2026-11-06, stable).

Crucially, the `MTP_message(...)` constructor call used for forum-topic
rehydration is GENERATED from the pinned `mtproto/scheme/api.tl` at run time.
v7.4.1 declares `message#7600b9d3` with two flag words (flags, flags2) and 36
generated constructor parameters; a hand-written call silently breaks on every
schema update. `--dump-mtp-message` prints the generated call for inspection.

Usage:
    python scripts/integrate_spark_prod.py \
        --tdesktop-root /path/to/tdesktop \
        --spark-root    /path/to/spark_desktop_prod/spark \
        --cmake-root    /path/to/spark_desktop_prod/cmake \
        [--verify | --dry-run | --dump-mtp-message | --self-test]
"""
from __future__ import annotations

import argparse
import dataclasses
import hashlib
import json
import re
import shutil
import sys
import tempfile
from pathlib import Path
from typing import Callable

PINNED_TAG = "v7.4.1"
BEGIN = "// Spark BEGIN: {hook}"
END = "// Spark END: {hook}"
SPARK_INCLUDES_HEADER = "// Spark includes"


# ---------------------------------------------------------------------------
# api.tl -> generated MTP_message constructor call
# ---------------------------------------------------------------------------

@dataclasses.dataclass(frozen=True)
class TlParam:
    name: str
    tl_type: str
    optional: bool


# Bare MTP type used by tdesktop's code generator for a TL type. Optional
# fields are still passed as default-constructed values; the flags word decides
# whether they are serialized. Names follow the real generated ctor: boxed
# helpers are MTP_int/MTP_string/MTP_long and default-constructed wrappers are
# MTPint/MTPstring/MTPlong (see MTPDmessage's constructor in the generated
# scheme.h, which is the authority these entries must match).
TYPE_DEFAULTS: dict[str, str] = {
    "#": "MTP_flags(sparkFlags)",
    "int": "MTPint()",
    "long": "MTPlong()",
    "string": "MTPstring()",
    "Peer": "MTPPeer()",
    "MessageFwdHeader": "MTPMessageFwdHeader()",
    "MessageReplyHeader": "MTPMessageReplyHeader()",
    "MessageMedia": "MTPMessageMedia()",
    "ReplyMarkup": "MTPReplyMarkup()",
    "MessageReplies": "MTPMessageReplies()",
    "MessageReactions": "MTPMessageReactions()",
    "FactCheck": "MTPFactCheck()",
    "SuggestedPost": "MTPSuggestedPost()",
    "RichMessage": "MTPRichMessage()",
    "Vector<MessageEntity>": "MTPVector<MTPMessageEntity>()",
    "Vector<RestrictionReason>": "MTPVector<MTPRestrictionReason>()",
}

# Values that must come from the archived snapshot rather than a default.
# `entities` is rebuilt through tdesktop's own Api::EntitiesToMTP() so the
# generated MTPVector is exactly what the code generator would have produced.
NAMED_VALUES: dict[str, str] = {
    "id": "MTP_int(static_cast<int>(snapshot.msgId))",
    "peer_id": "peerToMTP(peer->id)",
    "from_id": "sparkFromId",
    "date": "MTP_int(static_cast<int>(snapshot.date))",
    "message": "MTP_string(snapshot.textPlain)",
    "entities": "sparkEntityVector",
    "ttl_period": "MTP_int(static_cast<int>(snapshot.ttlPeriod))",
}


def parse_message_params(api_tl: Path) -> list[TlParam]:
    """Return the exact generated-constructor parameter list for TL `message`.

    `true` flag markers (e.g. ``out:flags.1?true``) live inside the flags
    bitmask and are NOT constructor parameters, so they are dropped.

    `api.tl` declares two flag words (``flags:#`` and ``flags2:#``), but
    tdesktop's code generator merges both into a single 64-bit
    `MTPDmessage::Flag` enum (flags2.N becomes bit N+32) and emits exactly ONE
    `MTPflags<MTPDmessage::Flags>` parameter. `flags2` is therefore not a
    constructor parameter either.
    """
    declaration: str | None = None
    for raw in api_tl.read_text(encoding="utf-8").splitlines():
        line = raw.strip()
        if line.startswith("message#"):
            declaration = line.split("=", 1)[0]
            break
    if declaration is None:
        raise RuntimeError("api.tl: 'message#<crc>' constructor not found")

    declaration = re.sub(r"^message#[0-9a-fA-F]+\s*", "", declaration).strip()
    params: list[TlParam] = []
    for token in declaration.split():
        if ":" not in token:
            continue
        name, tl_type = token.split(":", 1)
        if tl_type.endswith("?true"):
            continue  # flag marker, encoded in the flags word
        if name == "flags2":
            continue  # merged into the single generated flags word
        optional = "?" in tl_type
        bare = tl_type.split("?", 1)[-1]
        params.append(TlParam(name=name, tl_type=bare, optional=optional))
    return params


def render_mtp_message_call(api_tl: Path) -> str:
    params = parse_message_params(api_tl)
    if not params:
        raise RuntimeError("api.tl: no constructor parameters parsed")
    lines: list[str] = []
    for index, param in enumerate(params, 1):
        value = NAMED_VALUES.get(param.name) or TYPE_DEFAULTS.get(param.tl_type)
        if value is None:
            raise RuntimeError(
                f"api.tl: unmapped type {param.tl_type!r} for field "
                f"{param.name!r}; add it to TYPE_DEFAULTS"
            )
        comma = "," if index < len(params) else ""
        lines.append(f"\t\t{value}{comma} // {index}. {param.name}: {param.tl_type}")
    body = "\n".join(lines)
    return (
        f"\t// Generated from api.tl ({len(params)} constructor params).\n"
        "\tconst MTPMessage sparkMessage = MTP_message(\n"
        f"{body}\n"
        "\t);"
    )


# ---------------------------------------------------------------------------
# Idempotent text surgery primitives
# ---------------------------------------------------------------------------

class IntegrationError(RuntimeError):
    pass


def comment_prefix(relative_path: str) -> str:
    """CMake files need '#'; C++ sources/headers need '//'."""
    name = relative_path.rsplit("/", 1)[-1]
    return "#" if name == "CMakeLists.txt" or name.endswith(".cmake") else "//"


def markers(hook: str, prefix: str = "//") -> tuple[str, str]:
    return (BEGIN.format(hook=hook).replace("// Spark", prefix + " Spark"),
            END.format(hook=hook).replace("// Spark", prefix + " Spark"))


def ensure_block(text: str, hook: str, snippet: str) -> tuple[str, bool]:
    """Insert a marker-wrapped snippet, or replace the existing block."""
    begin, end = markers(hook)
    pattern = re.compile(
        re.escape(begin) + r".*?" + re.escape(end) + r"\n?",
        re.DOTALL,
    )
    existing = pattern.search(text)
    new_block = f"{begin}\n{snippet.rstrip()}\n{end}\n"
    if existing:
        if existing.group(0) == new_block:
            return text, False
        return text[: existing.start()] + new_block + text[existing.end() :], True
    return text, True  # caller positions it


def ensure_spark_includes(text: str, includes: list[str]) -> tuple[str, bool]:
    """Append a dedicated `// Spark includes` block at the BOTTOM of the
    include list (AyuGramDesktop AGENTS.md convention)."""
    block_lines = [
        SPARK_INCLUDES_HEADER,
        *(f'#include "{item}"' for item in includes),
    ]
    block = "\n".join(block_lines) + "\n"
    if SPARK_INCLUDES_HEADER in text:
        # Replace a stale block so re-running against a new Spark version is
        # still deterministic and keeps the block at the very bottom.
        pattern = re.compile(
            r"^\s*" + re.escape(SPARK_INCLUDES_HEADER) + r"\n"
            r"(?:^#include [^\n]*\n)*",
            re.MULTILINE,
        )
        match = pattern.search(text)
        if match:
            replacement = block if match.group(0).startswith("// Spark includes") else "\n" + block
            return text[: match.start()] + replacement + text[match.end() :], replacement != match.group(0)
    include_lines = list(re.finditer(r"^#include[^\n]*$", text, re.MULTILINE))
    if not include_lines:
        raise IntegrationError("no #include lines found to anchor Spark includes")
    insert_at = include_lines[-1].end()
    return text[:insert_at] + "\n\n" + block.rstrip() + "\n" + text[insert_at:], True


def insert_after_anchor(text: str, anchor: str, block: str) -> str:
    pattern = re.compile(anchor, re.MULTILINE)
    match = pattern.search(text)
    if not match:
        raise IntegrationError(f"anchor not found: {anchor!r}")
    return text[: match.end()] + "\n" + block.rstrip() + "\n" + text[match.end() :]


def insert_after_function_open(text: str, signature: str, block: str) -> str:
    """Insert immediately after the opening brace of a function definition.

    Handles multi-line signatures such as `void Session::processMessages(\\n...`
    by scanning forward for the first `{` after the matched signature.
    """
    pattern = re.compile(signature, re.MULTILINE)
    match = pattern.search(text)
    if not match:
        raise IntegrationError(f"function signature not found: {signature!r}")
    brace = text.find("{", match.end())
    if brace < 0:
        raise IntegrationError(f"no opening brace after: {signature!r}")
    return text[: brace + 1] + "\n" + block.rstrip() + "\n" + text[brace + 1 :]


def insert_after_function(text: str, signature: str, block: str) -> str:
    """Insert a full, free-standing definition AFTER a complete function.

    Brace matching ignores braces inside string/char literals and comments,
    which is sufficient for the tdesktop translation units we anchor on.
    """
    pattern = re.compile(signature, re.MULTILINE)
    match = pattern.search(text)
    if not match:
        raise IntegrationError(f"function signature not found: {signature!r}")
    opened = text.find("{", match.end())
    if opened < 0:
        raise IntegrationError(f"no opening brace after: {signature!r}")
    depth = 0
    index = opened
    in_line_comment = in_block_comment = in_string = in_char = False
    while index < len(text):
        ch = text[index]
        nxt = text[index + 1] if index + 1 < len(text) else ""
        if in_line_comment:
            if ch == "\n":
                in_line_comment = False
        elif in_block_comment:
            if ch == "*" and nxt == "/":
                in_block_comment = False
                index += 1
        elif in_string:
            if ch == "\\":
                index += 1
            elif ch == '"':
                in_string = False
        elif in_char:
            if ch == "\\":
                index += 1
            elif ch == "'":
                in_char = False
        elif ch == "/" and nxt == "/":
            in_line_comment = True
            index += 1
        elif ch == "/" and nxt == "*":
            in_block_comment = True
            index += 1
        elif ch == '"':
            in_string = True
        elif ch == "'":
            in_char = True
        elif ch == "{":
            depth += 1
        elif ch == "}":
            depth -= 1
            if depth == 0:
                return (text[: index + 1] + "\n\n" + block.rstrip()
                        + "\n" + text[index + 1 :])
        index += 1
    raise IntegrationError(f"unbalanced braces after: {signature!r}")


# ---------------------------------------------------------------------------
# Hook definitions (real v7.4.1 symbols)
# ---------------------------------------------------------------------------

@dataclasses.dataclass
class Hook:
    hook_id: str
    relative_path: str
    includes: tuple[str, ...]
    signature: str
    body_builder: Callable[[Path], str]
    # "body" injects inside the anchored function; "full_function" inserts a
    # complete free-standing definition after the anchored function ends.
    kind: str = "body"


def rehydration_body(api_tl: Path) -> str:
    """A complete `Data::Session::addSparkDeletedMessage` definition plus the
    injector installation. The MTP_message(...) call inside is generated from
    api.tl, so it stays correct when Telegram adds/removes TL fields."""
    call = render_mtp_message_call(api_tl)
    return '''// Spark A.1.3: rebuild a local-only HistoryItem for an archived deletion.
// The TL object is passed exclusively to addNewMessage() and is NEVER
// serialized onto an MTProto connection; no TL flag is mutated. The flags word
// describes only which optional fields this local object carries, exactly as
// the code generator expects.
HistoryItem *Session::addSparkDeletedMessage(
\t\tSpark::PeerId sparkPeerId,
\t\tSpark::TopicRootId sparkTopicRootId,
\t\tconst Spark::DeletedRecord &record) {
\tconst auto &snapshot = record.snapshot;
\tconst auto peer = this->peer(PeerId(static_cast<std::uint64_t>(sparkPeerId)));
\tEntitiesInText sparkEntities;
\tconst auto sparkParsed = QJsonDocument::fromJson(snapshot.entitiesJson);
\tif (sparkParsed.isArray()) {
\t\tconst auto sparkArray = sparkParsed.array();
\t\tsparkEntities.reserve(sparkArray.size());
\t\tfor (const auto &sparkValue : sparkArray) {
\t\t\tconst auto sparkObject = sparkValue.toObject();
\t\t\tsparkEntities.push_back(EntityInText(
\t\t\t\tstatic_cast<EntityType>(sparkObject.value(
\t\t\t\t\tQStringLiteral("type")).toInt()),
\t\t\t\tsparkObject.value(QStringLiteral("offset")).toInt(),
\t\t\t\tsparkObject.value(QStringLiteral("length")).toInt(),
\t\t\t\tsparkObject.value(QStringLiteral("data")).toString()));
\t\t}
\t}
\tconst auto sparkEntityVector = Api::EntitiesToMTP(
\t\t&session(),
\t\tsparkEntities,
\t\tApi::ConvertOption::WithLocal);
\tconst auto sparkHasFrom = (snapshot.senderId != 0);
\tconst auto sparkFromId = sparkHasFrom
\t\t? peerToMTP(PeerId(static_cast<std::uint64_t>(snapshot.senderId)))
\t\t: MTPPeer();
\tauto sparkFlags = MTPDmessage::Flags();
\tif (sparkHasFrom) {
\t\tsparkFlags |= MTPDmessage::Flag::f_from_id;
\t}
\tif (!sparkEntities.isEmpty()) {
\t\tsparkFlags |= MTPDmessage::Flag::f_entities;
\t}
\tif (snapshot.ttlPeriod > 0) {
\t\tsparkFlags |= MTPDmessage::Flag::f_ttl_period;
\t}
''' + call + '''
\tauto *sparkItem = addNewMessage(
\t\tsparkMessage,
\t\tMessageFlags(),
\t\tNewMessageType::Existing);
\tif (sparkItem) {
\t\tsparkItem->setSparkDeleted(true, record.deletedAt);
\t\tif (sparkTopicRootId != Spark::kNoTopic) {
\t\t\tif (const auto sparkForum = history(peer)->asForum()) {
\t\t\t\tif (auto *sparkTopic = sparkForum->topicFor(
\t\t\t\t\t\tMsgId(static_cast<std::int64_t>(sparkTopicRootId)))) {
\t\t\t\t\tsparkTopic->applyItemAdded(sparkItem);
\t\t\t\t}
\t\t\t}
\t\t}
\t}
\treturn sparkItem;
}

namespace {

[[nodiscard]] bool SparkInjectDeletedItem(
\t\tSpark::PeerId peerId,
\t\tSpark::TopicRootId topicRootId,
\t\tconst Spark::DeletedRecord &record) {
\tauto &sparkAccount = Core::App().activeAccount();
\tauto *sparkSession = sparkAccount.maybeSession();
\treturn sparkSession
\t\t&& (sparkSession->data().addSparkDeletedMessage(
\t\t\tpeerId,
\t\t\ttopicRootId,
\t\t\trecord) != nullptr);
}

// Static anchor: registers the rehydration seam before any topic slice loads.
const bool kSparkInjectorInstalled = [] {
\tSpark::setDeletedItemInjector(&SparkInjectDeletedItem);
\treturn true;
}();

} // namespace'''


def data_session_bodies(api_tl: Path) -> dict[str, str]:
    return {
        "data_session-receive": '''\t// Spark A.1.1: mirror the received TL payloads into the L1 RAM cache.
\t// This is the ONLY write on the receive path - zero SQLite statements.
\tQVector<Spark::MessageSnapshot> sparkSnapshots;
\tsparkSnapshots.reserve(data.size());
\tfor (const auto &sparkMessage : data) {
\t\tif (sparkMessage.type() != mtpc_message) {
\t\t\tcontinue;
\t\t}
\t\tconst auto &sparkData = sparkMessage.c_message();
\t\tSpark::MessageSnapshot snapshot;
\t\tsnapshot.accountId = static_cast<Spark::AccountId>(session().userId().bare);
\t\tsnapshot.peerId = static_cast<Spark::PeerId>(peerFromMTP(sparkData.vpeer_id()).value);
\t\tsnapshot.msgId = static_cast<Spark::MsgId>(IdFromMessage(sparkMessage).bare);
\t\tsnapshot.date = static_cast<Spark::TimeId>(sparkData.vdate().v);
\t\t// ttl_period is flag-guarded, so the generated accessor yields
\t\t// tl::conditional<MTPint>; value_or_empty() gives the int itself.
\t\tsnapshot.ttlPeriod = static_cast<Spark::TimeId>(
\t\t\tsparkData.vttl_period().value_or_empty());
\t\tsnapshot.textPlain = QString::fromUtf8(sparkData.vmessage().v);
\t\tsparkSnapshots.push_back(std::move(snapshot));
\t}
\tSpark::AntiDeleteController::instance().onMessagesReceived(
\t\tsparkSnapshots);''',
        "data_session-delete": '''\t// Spark A.1.2: archive non-channel deletions BEFORE upstream destroys
\t// the HistoryItem. `data` is QVector<MTPint>, hence `.v` (not `.bare`).
\tQVector<Spark::MsgId> sparkIds;
\tsparkIds.reserve(data.size());
\tfor (const auto &sparkId : data) {
\t\tsparkIds.push_back(static_cast<Spark::MsgId>(sparkId.v));
\t}
\tSpark::AntiDeleteController::instance().onRemoteDeletion(
\t\tstatic_cast<Spark::AccountId>(session().userId().bare),
\t\tstatic_cast<Spark::PeerId>(0),
\t\tsparkIds,
\t\tfalse);''',
        "data_session-dialog": '''\t// Spark B.2 (AyuGramDesktop issue #134): the local ghost watermark wins
\t// over the server's read_inbox_max_id after a client restart. The peer is
\t// resolved here because applyDialog() declares its own `peerId` further
\t// down, after this anchor.
\tif (const auto sparkDialogPeerId = peerFromMTP(data.vpeer())) {
\t\tSpark::GhostModeController::instance().reconcileDialog(
\t\t\tstatic_cast<Spark::AccountId>(session().userId().bare),
\t\t\tstatic_cast<Spark::PeerId>(sparkDialogPeerId.value),
\t\t\tSpark::kNoTopic,
\t\t\tstatic_cast<Spark::MsgId>(data.vread_inbox_max_id().v));
\t}''',
        "data_session-rehydrate": rehydration_body(api_tl),
    }


def build_hooks(api_tl: Path) -> list[Hook]:
    bodies = data_session_bodies(api_tl)
    return [
        Hook(
            "data_session-receive",
            "Telegram/SourceFiles/data/data_session.cpp",
            ("spark/features/anti_delete_controller.h", "spark/spark_types.h"),
            r"^void Session::processMessages\(\s*\n\s*const QVector<MTPMessage>",
            lambda _: bodies["data_session-receive"],
        ),
        Hook(
            "data_session-delete",
            "Telegram/SourceFiles/data/data_session.cpp",
            ("spark/features/anti_delete_controller.h", "spark/spark_types.h"),
            r"^void Session::processNonChannelMessagesDeleted\(",
            lambda _: bodies["data_session-delete"],
        ),
        Hook(
            "data_session-dialog",
            "Telegram/SourceFiles/data/data_session.cpp",
            ("spark/features/ghost_mode_controller.h", "spark/spark_types.h"),
            r"^void Session::applyDialog\(",
            lambda _: bodies["data_session-dialog"],
        ),
        Hook(
            "data_session-rehydrate",
            "Telegram/SourceFiles/data/data_session.cpp",
            (
                "spark/spark_host_adapter.h",
                "spark/spark_types.h",
                "api/api_text_entities.h",
                "data/data_forum.h",
                "data/data_peer.h",
                "data/data_peer_id.h",
                "data/data_session.h",
                "dialogs/dialogs_entry.h",
                "main/main_account.h",
                "ui/text/text_entity.h",
                "core/application.h",
            ),
            r"^void Session::processNonChannelMessagesDeleted\(",
            lambda _: bodies["data_session-rehydrate"],
            "full_function",
        ),
        Hook(
            "application-run-rust-anchor",
            "Telegram/SourceFiles/core/application.cpp",
            ("spark/rs/include/spark_rs.h",),
            r"^void Application::run\(\) \{",
            lambda _: '''\t// Spark Phase 5: explicit anchor that keeps the spark_rs staticlib and
\t// its CXX bridge registrations from being dead-stripped by the linker.
\tspark_rs::init_runtime();''',
        ),
        Hook(
            "forum-topic-rehydrate",
            "Telegram/SourceFiles/data/data_forum_topic.cpp",
            (
                "spark/features/anti_delete_controller.h",
                "spark/spark_host.h",
                "spark/spark_types.h",
            ),
            r"^void ForumTopic::applyTopic\(",
            lambda _: '''\t// Spark A.1.3: rehydrate archived deletions whenever this topic is
\t// (re)applied. The controller runs the SQLite range query off the GUI
\t// thread and marshals item injection back through host().runOnMain().
\tSpark::MessageIdRange sparkRange;
\tsparkRange.minId = 0;
\tsparkRange.maxId = 0x7FFFFFFF;
\tSpark::AntiDeleteController::instance().rehydrateForumTopicSlice(
\t\tSpark::host().activeAccountId(),
\t\tstatic_cast<Spark::PeerId>(peer()->id.value),
\t\tstatic_cast<Spark::TopicRootId>(_rootId.bare),
\t\tsparkRange);''',
        ),
        Hook(
            "element-deleted-indicator",
            "Telegram/SourceFiles/history/view/history_view_element.cpp",
            ("spark/spark_settings.h", "spark/spark_types.h"),
            r"^void Element::paintHighlight\(",
            lambda _: '''\t// Spark A.2: trash badge + dimmed bubble for locally deleted messages.
\tif (const auto sparkItem = data(); sparkItem && sparkItem->isSparkDeleted()) {
\t\tconst auto indicator = Spark::SparkSettings::deletedIndicator();
\t\tconst auto opacity = Spark::SparkSettings::deletedBubbleOpacity();
\t\tp.save();
\t\tif (indicator != Spark::DeletedIndicator::TrashBadge) {
\t\t\tp.setOpacity(opacity);
\t\t}
\t\tif (indicator != Spark::DeletedIndicator::DimmedBubble) {
\t\t\tp.setOpacity(1.0);
\t\t\tp.setBrush(QColor(0, 0, 0, 170));
\t\t\tp.setPen(Qt::NoPen);
\t\t\tconst QRect badge(width() - 20, 4, 16, 16);
\t\t\tp.drawRoundedRect(badge, 3, 3);
\t\t\tp.setPen(QColor(255, 255, 255));
\t\t\tp.drawText(badge, Qt::AlignCenter, QStringLiteral("×"));
\t\t}
\t\tp.restore();
\t}''',
        ),
        Hook(
            "list-widget-context-menu",
            "Telegram/SourceFiles/history/view/history_view_list_widget.cpp",
            ("spark/spark_host.h", "spark/spark_types.h"),
            r"^\t_menu = FillContextMenu\(this, request\);",
            lambda _: '''\t// Spark A.2: expose the archived edit/delete history for the message
\t// under the cursor. `overItem` is the item showContextMenu() already
\t// resolved; ListWidget has no `_element` member in this revision.
\tif (overItem) {
\t\tconst auto sparkPeerId = static_cast<Spark::PeerId>(
\t\t\toverItem->history()->peer->id.value);
\t\tconst auto sparkMsgId = static_cast<Spark::MsgId>(
\t\t\toverItem->id.bare);
\t\t_menu->addAction(
\t\t\tQStringLiteral("View Edit && Delete History"),
\t\t\t[sparkPeerId, sparkMsgId] {
\t\t\t\tSpark::host().showRevisionsBox(sparkPeerId, sparkMsgId);
\t\t\t});
\t}''',
            "after_anchor",
        ),
    ]


# ---------------------------------------------------------------------------
# CMake integration
# ---------------------------------------------------------------------------

CMAKE_BLOCK = '''
# ---- Spark Desktop (integrate_spark_prod.py) -----------------------------
# Modules live under Telegram/SourceFiles/spark/cmake/ (§5 Step 2.2).
include(SourceFiles/spark/cmake/spark_dependencies.cmake)
include(SourceFiles/spark/cmake/spark_sources.cmake)
include(SourceFiles/spark/cmake/spark_rust.cmake)

set(SPARK_COMPILED_SOURCES ${SPARK_CORE_SOURCES})
list(FILTER SPARK_COMPILED_SOURCES EXCLUDE REGEX "\\\\.py$")
list(FILTER SPARK_COMPILED_SOURCES EXCLUDE REGEX "_generated\\\\.h$")
target_sources(Telegram PRIVATE
    ${SPARK_CORE_HEADERS}
    ${SPARK_COMPILED_SOURCES})
target_include_directories(Telegram PRIVATE
    "${SPARK_SOURCE_ROOT}"
    "${SPARK_TL_GENERATED_DIR}")
target_link_libraries(Telegram PRIVATE spark_deps spark_rs_deps)
target_compile_definitions(Telegram PRIVATE
    SPARK_DESKTOP_BUILD=1
    SPARK_HAS_SPARK_RS=1
    SPARK_SDK_PATH="$<TARGET_FILE_DIR:Telegram>/spark_sdk")
foreach(spark_dep_target IN ITEMS spark_python_sdk spark_tl_names spark_rs_stage)
    if(TARGET ${spark_dep_target})
        add_dependencies(Telegram ${spark_dep_target})
    endif()
endforeach()
'''


def apply_cmake(text: str) -> tuple[str, bool]:
    prefix = comment_prefix("Telegram/CMakeLists.txt")
    begin, end = markers("cmake-build-graph", prefix)
    block = f"{begin}\n{CMAKE_BLOCK.strip()}\n{end}\n"
    pattern = re.compile(
        re.escape(begin) + r".*?" + re.escape(end) + r"\n?", re.DOTALL
    )
    existing = pattern.search(text)
    if existing:
        return (text, False) if existing.group(0) == block else (
            text[: existing.start()] + block + text[existing.end() :],
            True,
        )
    anchor = re.search(r"^add_executable\(Telegram[^\n]*\n", text, re.MULTILINE)
    if not anchor:
        raise IntegrationError("CMakeLists.txt: add_executable(Telegram ...) not found")
    return text[: anchor.end()] + "\n" + block + text[anchor.end() :], True


def apply_history_item_header(text: str) -> tuple[str, bool]:
    begin, end = markers("history_item-runtime-fields")
    block = f"""{begin}
public:
	[[nodiscard]] bool sparkDeleted() const noexcept {{ return _sparkDeleted; }}
	[[nodiscard]] bool isSparkDeleted() const noexcept {{ return sparkDeleted(); }}
	[[nodiscard]] qint64 sparkDeletedAt() const noexcept {{ return _sparkDeletedAt; }}
	void setSparkDeleted(bool deleted, qint64 deletedAt) noexcept {{
		_sparkDeleted = deleted;
		_sparkDeletedAt = deleted ? deletedAt : 0;
	}}
private:
	bool _sparkDeleted = false;
	qint64 _sparkDeletedAt = 0;
public:
{end}
"""
    if begin in text:
        pattern = re.compile(
            re.escape(begin) + r".*?" + re.escape(end) + r"\n?", re.DOTALL
        )
        existing = pattern.search(text)
        if existing:
            return (text, False) if existing.group(0) == block else (
                text[: existing.start()] + block + text[existing.end() :],
                True,
            )
    anchor = re.search(r"^class HistoryItem\b[^\n]*\{", text, re.MULTILINE)
    if not anchor:
        raise IntegrationError("history_item.h: class HistoryItem { ... } not found")
    return text[: anchor.end()] + "\n" + block + text[anchor.end() :], True


def apply_data_session_header(text: str) -> tuple[str, bool]:
    begin, end = markers("data_session-rehydrate-decl")
    block = f'''{begin}
	// Spark A.1.3: synthesize a local HistoryItem from an archived deletion.
	[[nodiscard]] HistoryItem *addSparkDeletedMessage(
		Spark::PeerId peerId,
		Spark::TopicRootId topicRootId,
		const Spark::DeletedRecord &record);
{end}
'''
    if begin in text:
        pattern = re.compile(
            re.escape(begin) + r".*?" + re.escape(end) + r"\n?", re.DOTALL
        )
        existing = pattern.search(text)
        if existing:
            return (text, False) if existing.group(0) == block else (
                text[: existing.start()] + block + text[existing.end() :],
                True,
            )
    anchor = re.search(
        r"^\t\[\[nodiscard\]\] HistoryItem \*message\(\s*$", text, re.MULTILINE
    )
    if not anchor:
        raise IntegrationError("data_session.h: message(PeerId, MsgId) decl not found")
    # Insert before the `public:` section's first message() overload.
    line_start = text.rfind("\n", 0, anchor.start()) + 1
    return text[:line_start] + block + text[line_start:], True


# ---------------------------------------------------------------------------
# Pinned Win64 library paths in the cmake_helpers submodule
# ---------------------------------------------------------------------------
# Telegram/build/prepare/prepare.py places the libwebp archives in the folder
# it selects through its own $X8664 variable (x86 / x64 / ARM64) and renames
# libwebp.lib to webp.lib. cmake/external/qt/package.cmake hardcodes the
# 32-bit folder for every Windows target, so a win64 link line points at a
# directory the preparation never creates. The same file names zlib's archives
# zlibstatic.lib / zlibstaticd.lib, while the prepared tree builds zlib with
# OUTPUT_NAME zs and cmake/external/zlib/CMakeLists.txt links libzs.lib /
# libzsd.lib. Both mismatches surface as a missing input on the Telegram.exe
# link line.

QT_PACKAGE_PATH = "cmake/external/qt/package.cmake"
OPTIONS_WIN_PATH = "cmake/options_win.cmake"

# tdesktop hardens the dependent-DLL search path to System32 only. Spark adds
# genuinely redistributable dependencies that must ship beside the executable;
# python311.dll in particular CANNOT be delay-loaded because pybind11 imports
# Python data symbols (__imp_PyType_Type), which LNK1194 rejects. Widening the
# flag to SYSTEM32|APPLICATION_DIR keeps the hardening (no PATH, no working
# directory, no user directories) while allowing the application's own folder.
OPTIONS_WIN_EDITS = (
    (
        "win-dependent-load-flag",
        "/DEPENDENTLOADFLAG:0x800\n",
        "/DEPENDENTLOADFLAG:0xA00\n",
    ),
)

QT_PACKAGE_EDITS = (
    (
        "qt-libwebp-arch-path",
        """            set(WebP_LIBRARY ${libs_loc}/libwebp/out/release-static/x86/lib/webp.lib)
            set(WebP_demux_LIBRARY ${libs_loc}/libwebp/out/release-static/x86/lib/webpdemux.lib)
            set(WebP_mux_LIBRARY ${libs_loc}/libwebp/out/release-static/x86/lib/webpmux.lib)
""",
        """            if (build_winarm)
                set(webp_arch_folder ARM64)
            elseif (build_win64)
                set(webp_arch_folder x64)
            else()
                set(webp_arch_folder x86)
            endif()
            set(webp_arch_lib_loc ${libs_loc}/libwebp/out/release-static/${webp_arch_folder}/lib)
            set(WebP_LIBRARY ${webp_arch_lib_loc}/webp.lib)
            set(WebP_demux_LIBRARY ${webp_arch_lib_loc}/webpdemux.lib)
            set(WebP_mux_LIBRARY ${webp_arch_lib_loc}/webpmux.lib)
""",
    ),
    (
        "qt-zlib-archive-names",
        """            set(ZLIB_LIBRARY_DEBUG ${libs_loc}/zlib/Debug/zlibstaticd.lib)
            set(ZLIB_LIBRARY_RELEASE ${libs_loc}/zlib/Release/zlibstatic.lib)
""",
        """            set(ZLIB_LIBRARY_DEBUG ${libs_loc}/zlib/Debug/libzsd.lib)
            set(ZLIB_LIBRARY_RELEASE ${libs_loc}/zlib/Release/libzs.lib)
""",
    ),
)


def apply_qt_package_paths(text: str) -> tuple[str, bool]:
    """Point the Qt wrap libraries at the artifacts preparation produces."""
    prefix = comment_prefix(QT_PACKAGE_PATH)
    changed = False
    for hook_id, upstream, fixed in QT_PACKAGE_EDITS:
        begin, end = markers(hook_id, prefix)
        block = f"{begin}\n{fixed.rstrip()}\n{end}\n"
        pattern = re.compile(
            re.escape(begin) + r".*?" + re.escape(end) + r"\n?", re.DOTALL
        )
        existing = pattern.search(text)
        if existing:
            if existing.group(0) != block:
                text = text[: existing.start()] + block + text[existing.end() :]
                changed = True
            continue
        if upstream not in text:
            raise IntegrationError(
                f"{QT_PACKAGE_PATH}: neither the {hook_id} block nor the "
                f"upstream lines it replaces are present"
            )
        text = text.replace(upstream, block, 1)
        changed = True
    return text, changed


def apply_data_session_source_includes(text: str) -> tuple[str, bool]:
    """Give data_session.cpp the Qt JSON types its Spark hook uses.

    The rehydration hook reads the archived entities blob through
    QJsonDocument::fromJson(), whose array() needs the complete QJsonArray
    type. data_session.cpp does not otherwise name those types.
    """
    relative = "Telegram/SourceFiles/data/data_session.cpp"
    prefix = comment_prefix(relative)
    begin, end = markers("data_session-qt-includes", prefix)
    wanted = ("QtCore/QJsonArray", "QtCore/QJsonDocument")
    block = f"{begin}\n" + "\n".join(f"#include <{i}>" for i in wanted) + f"\n{end}\n"
    pattern = re.compile(
        re.escape(begin) + r".*?" + re.escape(end) + r"\n?", re.DOTALL
    )
    existing = pattern.search(text)
    if existing:
        if existing.group(0) == block:
            return text, False
        return text[: existing.start()] + block + text[existing.end() :], True
    missing = [f"#include <{i}>" for i in wanted if f"#include <{i}>" not in text]
    if not missing:
        return text, False
    anchor = text.find(SPARK_INCLUDES_HEADER)
    if anchor < 0:
        raise IntegrationError(
            f"{relative}: '{SPARK_INCLUDES_HEADER}' block not found"
        )
    line_start = text.rfind("\n", 0, anchor) + 1
    return text[:line_start] + block + "\n" + text[line_start:], True


def apply_data_stories_header(text: str) -> tuple[str, bool]:
    """Give Data::Stories a Spark runtime seam for local story read state.

    `bumpReadTill()` is the only place that advances the local read watermark
    without queueing an MTP request, and it is private. This mirrors the
    HistoryItem runtime-field pattern: a local-only entry point, no wire change.
    """
    begin, end = markers("data_stories-local-read-till")
    block = f"""{begin}
	// Spark B: advance the LOCAL story read watermark and repaint the rings.
	// No MTPstories_ReadStories is queued; sendMarkAsReadRequests() is only
	// reached through markAsRead().
	void setSparkLocalReadTill(Spark::PeerId peerId, Spark::StoryId maxId) {{
		bumpReadTill(
			::PeerId(static_cast<std::uint64_t>(peerId)),
			static_cast<::StoryId>(maxId));
	}}
{end}
"""
    pattern = re.compile(
        re.escape(begin) + r".*?" + re.escape(end) + r"\n?", re.DOTALL
    )
    existing = pattern.search(text)
    if existing:
        return (text, False) if existing.group(0) == block else (
            text[: existing.start()] + block + text[existing.end() :],
            True,
        )
    anchor = re.search(
        r"^class Stories final[^\n]*\{\npublic:\n", text, re.MULTILINE
    )
    if not anchor:
        raise IntegrationError(
            "data_stories.h: class Stories { public: ... } not found"
        )
    return text[: anchor.end()] + block + text[anchor.end() :], True


def apply_options_win(text: str) -> tuple[str, bool]:
    """Widen the dependent-DLL search to include the application directory."""
    prefix = comment_prefix(OPTIONS_WIN_PATH)
    begin, end = markers("win-dependent-load-flag", prefix)
    changed = False
    for hook_id, upstream, fixed in OPTIONS_WIN_EDITS:
        begin, end = markers(hook_id, prefix)
        block = f"{begin}\n        {fixed.strip()}\n{end}\n"
        pattern = re.compile(
            re.escape(begin) + r".*?" + re.escape(end) + r"\n?", re.DOTALL
        )
        existing = pattern.search(text)
        if existing:
            if existing.group(0) != block:
                text = text[: existing.start()] + block + text[existing.end() :]
                changed = True
            continue
        if upstream not in text:
            raise IntegrationError(
                f"{OPTIONS_WIN_PATH}: neither the {hook_id} block nor the "
                f"upstream line it replaces is present"
            )
        text = text.replace(upstream, block, 1)
        changed = True
    return text, changed


# ---------------------------------------------------------------------------
# Driver
# ---------------------------------------------------------------------------

@dataclasses.dataclass
class Result:
    path: str
    action: str


def process(root: Path, api_tl: Path, verify: bool, dry_run: bool) -> list[Result]:
    hooks = build_hooks(api_tl)
    results: list[Result] = []
    files: dict[str, list[Hook]] = {}
    for hook in hooks:
        files.setdefault(hook.relative_path, []).append(hook)

    for relative, file_hooks in files.items():
        path = root / relative
        if not path.exists():
            raise IntegrationError(f"missing upstream file: {path}")
        original = path.read_text(encoding="utf-8")
        text = original
        for hook in file_hooks:
            begin, _ = markers(hook.hook_id)
            if verify:
                if text.count(begin) != 1:
                    raise IntegrationError(
                        f"{relative}: hook {hook.hook_id} "
                        f"present {text.count(begin)} times (expected 1)"
                    )
                results.append(Result(relative, f"verified:{hook.hook_id}"))
                continue
            snippet = hook.body_builder(api_tl)
            if begin in text:
                # Idempotent: replace the marker-wrapped block only when the
                # generated body actually changed (e.g. a new api.tl schema).
                refreshed, changed = ensure_block(text, hook.hook_id, snippet)
                text = refreshed
                results.append(
                    Result(relative, f"updated:{hook.hook_id}" if changed
                           else f"unchanged:{hook.hook_id}")
                )
                continue
            block_begin, block_end = markers(hook.hook_id)
            block = f"{block_begin}\n{snippet.rstrip()}\n{block_end}\n"
            try:
                if hook.kind == "full_function":
                    text = insert_after_function(text, hook.signature, block)
                elif hook.kind == "after_anchor":
                    text = insert_after_anchor(text, hook.signature, block)
                else:
                    text = insert_after_function_open(text, hook.signature, block)
            except IntegrationError as error:
                raise IntegrationError(
                    f"{relative}/{hook.hook_id}: {error}"
                ) from error
            results.append(Result(relative, f"injected:{hook.hook_id}"))
        if not verify:
            text, changed = ensure_spark_includes(
                text,
                sorted({inc for hook in file_hooks for inc in hook.includes}),
            )
            if changed:
                results.append(Result(relative, "includes"))
        if not verify and not dry_run and text != original:
            path.write_text(text, encoding="utf-8")

    # Header + CMake edits. The third element lists the Spark headers the edit
    # makes the file reference; they are appended as a `// Spark includes`
    # block so the injected declarations always see Spark:: types.
    header_edits: list[
        tuple[str, Callable[[str], tuple[str, bool]], tuple[str, ...]]
    ] = [
        ("Telegram/SourceFiles/history/history_item.h",
         apply_history_item_header, ()),
        ("Telegram/SourceFiles/data/data_session.h",
         apply_data_session_header, ("spark/spark_types.h",)),
        ("Telegram/SourceFiles/data/data_session.cpp",
         apply_data_session_source_includes, ()),
        ("Telegram/SourceFiles/data/data_stories.h",
         apply_data_stories_header, ("spark/spark_types.h",)),
        (QT_PACKAGE_PATH, apply_qt_package_paths, ()),
        (OPTIONS_WIN_PATH, apply_options_win, ()),
        ("Telegram/CMakeLists.txt", lambda t: (apply_cmake(t)), ()),
    ]
    for relative, edit, includes in header_edits:
        path = root / relative
        if not path.exists():
            raise IntegrationError(f"missing upstream file: {path}")
        original = path.read_text(encoding="utf-8")
        text, changed = edit(original)
        if includes:
            if verify:
                if SPARK_INCLUDES_HEADER not in text:
                    raise IntegrationError(
                        f"{relative}: missing the '{SPARK_INCLUDES_HEADER}' block"
                    )
                for item in includes:
                    if f'#include "{item}"' not in text:
                        raise IntegrationError(
                            f"{relative}: missing #include \"{item}\""
                        )
                results.append(Result(relative, "verified:includes"))
            else:
                text, includes_changed = ensure_spark_includes(
                    text, list(includes))
                changed = changed or includes_changed
                if includes_changed:
                    results.append(Result(relative, "includes"))
        for hook_id, label in (
            ("history_item-runtime-fields", "history_item.h"),
            ("data_session-rehydrate-decl", "data_session.h"),
            ("data_stories-local-read-till", "data_stories.h"),
            ("data_session-qt-includes", "data_session.cpp"),
            ("cmake-build-graph", "CMakeLists.txt"),
            ("qt-libwebp-arch-path", "package.cmake"),
            ("qt-zlib-archive-names", "package.cmake"),
            ("win-dependent-load-flag", "options_win.cmake"),
        ):
            prefix = comment_prefix(relative)
            if markers(hook_id, prefix)[0] in text:
                if verify and text.count(markers(hook_id, prefix)[0]) != 1:
                    raise IntegrationError(f"{relative}: duplicate {hook_id}")
                results.append(
                    Result(relative, f"verified:{label}" if verify else
                           ("updated" if changed else f"unchanged:{label}"))
                )
        if not verify and not dry_run and changed:
            path.write_text(text, encoding="utf-8")
    return results


def self_test(api_tl: Path, fixture: Path) -> int:
    """Copy a fixture tree and prove integration is byte-idempotent."""
    with tempfile.TemporaryDirectory(prefix="spark_integration_") as tmp:
        work = Path(tmp) / "tdesktop"
        shutil.copytree(fixture, work)
        first = process(work, api_tl, verify=False, dry_run=False)
        snapshot = {
            p.relative_to(work).as_posix(): hashlib.sha256(p.read_bytes()).hexdigest()
            for p in work.rglob("*") if p.is_file()
        }
        second = process(work, api_tl, verify=False, dry_run=False)
        after = {
            p.relative_to(work).as_posix(): hashlib.sha256(p.read_bytes()).hexdigest()
            for p in work.rglob("*") if p.is_file()
        }
        verify = process(work, api_tl, verify=True, dry_run=False)
        drift = [k for k in snapshot if snapshot[k] != after.get(k)]
        print(f"self-test: injected={len(first)} second_pass={len(second)} "
              f"verified={len(verify)} byte_drift={len(drift)}")
        if drift:
            print("drift:", drift[:10], file=sys.stderr)
            return 1
        if any(r.action.startswith("injected") for r in second):
            print("second pass injected new hooks (not idempotent)", file=sys.stderr)
            return 1
        return 0


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--tdesktop-root", type=Path, help="tdesktop checkout root")
    parser.add_argument("--spark-root", type=Path, help="Spark source root")
    parser.add_argument("--cmake-root", type=Path, help="Spark CMake modules root")
    parser.add_argument("--api-tl", type=Path, help="path to mtproto/scheme/api.tl")
    parser.add_argument("--tag", default=PINNED_TAG, help="expected upstream tag")
    parser.add_argument("--verify", action="store_true", help="check only, never write")
    parser.add_argument("--dry-run", action="store_true", help="compute but do not write")
    parser.add_argument("--dump-mtp-message", action="store_true",
                        help="print the generated MTP_message call and exit")
    parser.add_argument("--self-test", type=Path, metavar="FIXTURE",
                        help="run an idempotency self-test against a fixture tree")
    parser.add_argument("--json", action="store_true", help="emit machine-readable JSON")
    args = parser.parse_args()

    api_tl = args.api_tl
    if api_tl is None and args.tdesktop_root:
        api_tl = (args.tdesktop_root /
                  "Telegram/SourceFiles/mtproto/scheme/api.tl")
    if args.dump_mtp_message:
        if api_tl is None or not api_tl.exists():
            print("--dump-mtp-message requires a valid --api-tl", file=sys.stderr)
            return 2
        print(render_mtp_message_call(api_tl))
        return 0
    if args.self_test is not None:
        if api_tl is None or not api_tl.exists():
            print("--self-test requires a valid --api-tl", file=sys.stderr)
            return 2
        return self_test(api_tl, args.self_test)
    if args.tdesktop_root is None:
        parser.error("--tdesktop-root is required unless --self-test/--dump-mtp-message")
    if api_tl is None or not api_tl.exists():
        print("api.tl not found; pass --api-tl explicitly", file=sys.stderr)
        return 2
    if args.tag != PINNED_TAG:
        print(f"warning: expected upstream tag {PINNED_TAG}, got {args.tag}",
              file=sys.stderr)

    try:
        results = process(args.tdesktop_root, api_tl, args.verify, args.dry_run)
    except IntegrationError as error:
        print(f"INTEGRATION FAILED: {error}", file=sys.stderr)
        return 1
    if args.json:
        print(json.dumps([dataclasses.asdict(r) for r in results], indent=2))
    else:
        for result in results:
            print(f"{result.action:32s} {result.path}")
        print(f"total: {len(results)} hook checks | tag {args.tag}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
