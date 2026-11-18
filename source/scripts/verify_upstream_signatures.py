#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""Verify Spark's C++ assumptions against the pinned upstream tdesktop tag.

Pinned tag: v7.4.1 (stable, 2026-11-06). Offline by default: reads the pinned
header snapshots shipped in ``upstream/v7.4.1/``. With ``--fetch`` it downloads
the same files from raw.githubusercontent.com at the pinned tag and compares
them to the snapshots (detecting a silently changed pin).

Exit codes: 0 = all checks pass, 1 = signature mismatch, 2 = I/O/network error.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import re
import sys
import urllib.request
from pathlib import Path

PINNED_TAG = "v7.4.1"
RAW = ("https://raw.githubusercontent.com/telegramdesktop/tdesktop/"
       f"{PINNED_TAG}/Telegram/SourceFiles/")

# Each rule: (relative pinned file, description, regex). Every regex MUST match
# at least once or the whole check fails. These are the exact accessors Spark's
# C++ code and integrate_spark_prod.py rely on.
RULES: list[tuple[str, str, str]] = [
    ("data/data_msg_id.h", "MsgId::bare int64",
     r"struct MsgId \{[\s\S]{0,1200}?int64 bare = 0;"),
    ("data/data_msg_id.h", "FullMsgId{peer,msg}",
     r"struct FullMsgId \{[\s\S]{0,600}?MsgId msg = 0;"),
    ("data/data_peer_id.h", "PeerId::value",
     r"struct PeerId \{[\s\S]{0,300}?BareId value = 0;"),
    ("history/history_item.h", "HistoryItem::id is MsgId (not FullMsgId)",
     r"\bMsgId id = 0;"),
    ("history/history_item.h", "originalText() accessor",
     r"\[\[nodiscard\]\] const TextWithEntities &originalText\(\) const;"),
    ("history/history_item.h", "mainView() accessor",
     r"\[\[nodiscard\]\] HistoryView::Element \*mainView\(\) const"),
    ("history/history_item.h", "topicRootId() accessor",
     r"\[\[nodiscard\]\] MsgId topicRootId\(\) const;"),
    ("history/history_item.h", "ttlDestroyAt() (v7.4.1 has NO ttlPeriod())",
     r"\[\[nodiscard\]\] TimeId ttlDestroyAt\(\) const"),
    ("history/history_item.h", "NO setTopicRootId() in v7.4.1",
     r"^(?!.*setTopicRootId).*$"),
    ("history/history_item.h", "setText(TextWithEntities)",
     r"void setText\(TextWithEntities textWithEntities\);"),
    ("data/data_session.h", "processMessages(MTPVector<MTPMessage>, NewMessageType)",
     r"void processMessages\(\s*const MTPVector<MTPMessage> &data,\s*NewMessageType type\);"),
    ("data/data_session.h", "processMessages(QVector<MTPMessage>, NewMessageType)",
     r"void processMessages\(\s*const QVector<MTPMessage> &data,\s*NewMessageType type\);"),
    ("data/data_session.h", "processNonChannelMessagesDeleted (renamed)",
     r"void processNonChannelMessagesDeleted\(const QVector<MTPint> &data\);"),
    ("data/data_session.h", "message(PeerId, MsgId)",
     r"\[\[nodiscard\]\] HistoryItem \*message\(\s*PeerId peerId,\s*MsgId itemId\) const;"),
    ("data/data_session.h", "addNewMessage(MTPMessage, MessageFlags, NewMessageType)",
     r"HistoryItem \*addNewMessage\(\s*const MTPMessage &data,\s*MessageFlags localFlags,\s*NewMessageType type\);"),
    ("data/data_session.h", "applyDialog(Folder*, MTPDdialog)",
     r"void applyDialog\(\s*Folder \*requestFolder,\s*const MTPDdialog &data\);"),
    ("data/data_forum_topic.h", "ForumTopic::applyItemAdded (topic registration)",
     r"void applyItemAdded\(not_null<HistoryItem\*> item\);"),
    ("data/data_forum_topic.h", "ForumTopic::rootId()",
     r"\[\[nodiscard\]\] MsgId rootId\(\) const;"),
    ("apiwrap.h", "ApiWrap::sendAction",
     r"void sendAction\(const SendAction &action\);"),
    ("apiwrap.h", "ApiWrap::sendMessage",
     r"void sendMessage\("),
    ("core/application.h", "Core::App()",
     r"\[\[nodiscard\]\] Application &App\(\);"),
    ("core/application.h", "Core::Application::run()",
     r"\bvoid run\(\);"),
    ("core/application.h", "activeAccount()",
     r"\[\[nodiscard\]\] Main::Account &activeAccount\(\) const;"),
    ("main/main_session.h", "Main::Session::userId() returns UserId",
     r"\[\[nodiscard\]\] UserId userId\(\) const;"),
    ("data/data_session.cpp", "NewMessageType::Existing is a real enumerator",
     r"NewMessageType::Existing"),
    ("data/data_session.cpp", "processMessages(QVector<MTPMessage>) is the real body",
     r"^void Session::processMessages\(\s*\n\s*const QVector<MTPMessage>"),
    ("data/data_session.cpp", "processNonChannelMessagesDeleted definition",
     r"^void Session::processNonChannelMessagesDeleted\(const QVector<MTPint>"),
    ("apiwrap.cpp", "MTP_int(item->id) - MsgId, not FullMsgId",
     r"MTP_int\(item->id\)"),
    ("core/application.cpp", "void Application::run() {",
     r"^void Application::run\(\) \{"),
]

# Paths that MUST NOT exist at v7.4.1 (the Phase 1-4 patches used them).
FORBIDDEN_PATHS = [
    "Telegram/SourceFiles/api/apiwrap.h",
    "Telegram/SourceFiles/api/apiwrap.cpp",
]


def read_pinned(root: Path, relative: str) -> str:
    path = root / "upstream" / PINNED_TAG / relative
    if not path.exists():
        raise FileNotFoundError(f"pinned snapshot missing: {path}")
    return path.read_text(encoding="utf-8")


def fetch(relative: str) -> str:
    url = RAW + relative
    request = urllib.request.Request(url, headers={"User-Agent": "spark-verify/1.0"})
    with urllib.request.urlopen(request, timeout=30) as response:
        return response.read().decode("utf-8")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parent.parent,
                        help="spark_desktop_prod root")
    parser.add_argument("--fetch", action="store_true",
                        help="download pinned files and compare to snapshots")
    parser.add_argument("--json", action="store_true")
    args = parser.parse_args()

    cache: dict[str, str] = {}
    results: list[dict[str, object]] = []
    failures = 0

    for relative, description, pattern in RULES:
        try:
            if relative not in cache:
                cache[relative] = read_pinned(args.root, relative)
            text = cache[relative]
            # The "NO setTopicRootId" rule is a negative assertion.
            if description.startswith("NO "):
                ok = "setTopicRootId" not in text
            else:
                ok = re.search(pattern, text, re.MULTILINE) is not None
            results.append({"file": relative, "check": description,
                            "status": "PASS" if ok else "FAIL"})
            failures += 0 if ok else 1
            if args.fetch:
                remote = fetch(relative)
                digest_local = hashlib.sha256(text.encode("utf-8")).hexdigest()
                digest_remote = hashlib.sha256(remote.encode("utf-8")).hexdigest()
                same = digest_local == digest_remote
                results.append({"file": relative, "check": "pinned snapshot == " + PINNED_TAG,
                                "status": "PASS" if same else "FAIL",
                                "local_sha256": digest_local,
                                "remote_sha256": digest_remote})
                failures += 0 if same else 1
        except (OSError, UnicodeError) as error:
            results.append({"file": relative, "check": description,
                            "status": "ERROR", "detail": str(error)})
            failures += 1

    # api.tl-driven check: message constructor must have two flag words.
    try:
        api_tl = read_pinned(args.root, "mtproto/scheme/api.tl")
        line = next(l for l in api_tl.splitlines() if l.startswith("message#"))
        fields = [t for t in line.split("=", 1)[0].split() if ":" in t]
        ctor_params = [t for t in fields if not t.split(":", 1)[1].endswith("?true")]
        has_two_flags = sum(1 for t in ctor_params if t.split(":", 1)[0].startswith("flags")) == 2
        results.append({"file": "mtproto/scheme/api.tl",
                        "check": f"message# has 2 flag words, {len(ctor_params)} ctor params",
                        "status": "PASS" if has_two_flags else "FAIL",
                        "ctor_params": len(ctor_params)})
        failures += 0 if has_two_flags else 1
    except (OSError, StopIteration, UnicodeError) as error:
        results.append({"file": "mtproto/scheme/api.tl", "check": "message# parse",
                        "status": "ERROR", "detail": str(error)})
        failures += 1

    forbidden_hits = [p for p in FORBIDDEN_PATHS if (args.root / p).exists()]
    results.append({"file": "layout", "check": "flat apiwrap.h path at " + PINNED_TAG,
                    "status": "PASS" if not forbidden_hits else "FAIL",
                    "detail": forbidden_hits})
    failures += len(forbidden_hits)

    if args.json:
        print(json.dumps({"tag": PINNED_TAG, "failures": failures,
                          "results": results}, indent=2))
    else:
        for row in results:
            print(f"{str(row['status']):6s} {str(row['file']):42s} {row['check']}")
        print(f"\n{PINNED_TAG}: {len(results) - failures}/{len(results)} checks passed")
    return 0 if failures == 0 else 1


if __name__ == "__main__":
    raise SystemExit(main())
