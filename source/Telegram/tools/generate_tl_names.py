#!/usr/bin/env python3
"""Spark Desktop - generate the MTP typeId -> TL_* name lookup table.

Parses a Telegram ``api.tl`` schema (constructors under ``---types---`` and
methods under ``---functions---``) and emits a self-contained C++ header with:

  * ``inline const std::unordered_map<mtpTypeId, std::string_view>
    kSparkTlNames``   (constructor id -> "TL_namespace_constructor")
  * ``inline const std::unordered_map<std::string_view, mtpTypeId>
    kSparkTlIds``     (reverse lookup)

Naming rule: ``"TL_" + namespace + "_" + constructor``; constructors with no
namespace become ``"TL_" + constructor``. ``messages.setTyping`` therefore
becomes ``TL_messages_setTyping`` and ``updateNewMessage`` becomes
``TL_updateNewMessage``.

Constructor ids come from the explicit ``#xxxxxxxx`` crc when present; for
id-less declarations a deterministic crc32 of the normalized declaration text
is used. Comments, section markers, nested ``Vector<...>`` generics and
``flags.N?type`` conditional parameters are all handled.

Usage:
    python generate_tl_names.py --api-tl path/to/api.tl --output out.h
"""

from __future__ import annotations

import argparse
import re
import sys
import zlib
from pathlib import Path


# ---------------------------------------------------------------------------
# TL parsing helpers
# ---------------------------------------------------------------------------

# A declaration header: "name" optionally followed by "#<8 hex digits>", then
# the parameter list. Names may contain dots (namespace.constructor).
_DECL_RE = re.compile(
    r"^\s*([A-Za-z_][A-Za-z0-9_.]*)"     # constructor / method name
    r"(?:\#([0-9a-fA-F]{8}))?"           # optional explicit crc32 id
    r"\s*(.*)$",                          # remainder (params)
    re.DOTALL,
)

_SECTION_RE = re.compile(r"^---(types|functions)---$")


def strip_comments(line: str) -> str:
    """Remove a ``//`` line comment. TL schemas contain no string literals, so
    a plain split is unambiguous (``#`` is part of an explicit id, not a
    comment marker)."""
    idx = line.find("//")
    if idx != -1:
        line = line[:idx]
    return line


def normalize_params(params: str) -> str:
    """Collapse whitespace outside of generic brackets into single spaces.

    This keeps ``Vector<...>`` / ``Vector<Vector<...>>`` / ``flags.0?true`` /
    ``%Type`` intact while producing a canonical, stable string suitable for
    the deterministic crc32 of id-less declarations.
    """
    tokens: list[str] = []
    buf: list[str] = []
    depth = 0
    for ch in params:
        if ch == "<":
            depth += 1
            buf.append(ch)
        elif ch == ">":
            depth = max(0, depth - 1)
            buf.append(ch)
        elif ch.isspace() and depth == 0:
            if buf:
                tokens.append("".join(buf))
                buf = []
        else:
            buf.append(ch)
    if buf:
        tokens.append("".join(buf))
    return " ".join(tokens)


def tl_name_for(constructor: str) -> str:
    """Apply the documented TL -> Python name rule."""
    parts = constructor.split(".")
    if len(parts) >= 2:
        namespace = parts[0]
        name = "_".join(parts[1:]).replace(".", "_")
        return "TL_" + namespace + "_" + name
    return "TL_" + constructor


def crc32_decl(constructor: str, params: str, result: str) -> int:
    """Deterministic crc32 used when a declaration has no explicit #id.

    The declaration is rebuilt without the explicit id and normalized so the
    result is stable for a given schema text (matching the 'TL crc/name'
    mapping requirement)."""
    normalized_params = normalize_params(params)
    decl = "%s %s = %s" % (constructor, normalized_params, result.strip())
    decl = re.sub(r"\s+", " ", decl).strip()
    return zlib.crc32(decl.encode("utf-8")) & 0xFFFFFFFF


def split_declaration(chunk: str):
    """Split a ``;``-terminated declaration into (name, id, params, result).

    Returns None for chunks that are not valid declarations (e.g. stray text).
    """
    text = chunk.strip().rstrip(";").strip()
    if not text or "=" not in text:
        return None
    # The result type is everything after the last '='. Parameter types never
    # contain '=' (they use ':' and '?' / flags.N?type).
    left, _, result = text.rpartition("=")
    match = _DECL_RE.match(left)
    if not match:
        return None
    constructor = match.group(1)
    explicit_id = match.group(2)
    params = match.group(3) or ""
    if explicit_id is not None:
        type_id = int(explicit_id, 16)
    else:
        type_id = crc32_decl(constructor, params, result)
    return constructor, type_id, normalize_params(params), result.strip()


def parse_api_tl(path: Path):
    """Return a deterministic list of (tl_name, type_id, section, constructor,
    params, result) tuples parsed from ``path``."""
    section = "types"
    pending: list[str] = []
    records: list[tuple] = []

    for raw_line in path.read_text(encoding="utf-8", errors="replace").splitlines():
        line = strip_comments(raw_line).strip()
        if not line:
            continue
        section_match = _SECTION_RE.match(line)
        if section_match:
            section = section_match.group(1)
            continue
        pending.append(line)
        # A declaration is complete when its accumulated text ends with ';'.
        # api.tl sometimes wraps a single declaration across several lines.
        while ";" in " ".join(pending):
            joined = " ".join(pending)
            head, _, tail = joined.partition(";")
            declaration = head + ";"
            pending = [tail.strip()] if tail.strip() else []
            parsed = split_declaration(declaration)
            if parsed is not None:
                constructor, type_id, params, result = parsed
                records.append((
                    tl_name_for(constructor),
                    type_id,
                    section,
                    constructor,
                    params,
                    result,
                ))
            # Loop again in case `tail` itself contains another ';'.
            if not any(";" in part for part in pending):
                break
    # Tolerate a trailing unterminated declaration (ignore it; it carries no
    # ';' so it cannot be a complete constructor).
    return records


# ---------------------------------------------------------------------------
# C++ header emission
# ---------------------------------------------------------------------------

_HEADER_PREAMBLE = """// Auto-generated by generate_tl_names.py - DO NOT EDIT.
// Deterministic for a given api.tl revision; regenerated whenever api.tl
// changes. Included by spark/plugins/schema_bridge.cpp via __has_include.
#pragma once

#include <cstdint>
#include <string_view>
#include <unordered_map>

namespace spark_tl {

// mtpTypeId is a 32-bit constructor crc in every tdesktop scheme. Spark's
// SchemaBridge aliases its own MtpTypeId to the upstream mtpTypeId (or to
// std::uint32_t in standalone builds), so these keys are assignment-compatible.
using mtpTypeId = std::uint32_t;
"""

_HEADER_EPILOGUE = """
} // namespace spark_tl
"""


def render_header(records, source: Path) -> str:
    # Deterministic order: sort by TL name, then by id. Deduplicate identical
    # (name, id) pairs while keeping a stable result.
    unique: dict[tuple[str, int], tuple] = {}
    for record in records:
        name, type_id = record[0], record[1]
        unique.setdefault((name, type_id), record)
    ordered = sorted(unique.values(), key=lambda r: (r[0], r[1]))

    lines = [
        _HEADER_PREAMBLE,
        "// Source schema: %s" % source.name,
        "// Constructors/methods emitted: %d" % len(ordered),
        "",
        "inline const std::unordered_map<mtpTypeId, std::string_view> "
        "kSparkTlNames = {",
    ]
    for name, type_id, section, constructor, params, result in ordered:
        lines.append(
            "\t{ 0x%08Xu, \"%s\" }, // %s: %s %s = %s"
            % (type_id, name, section, constructor, params, result)
        )
    lines.append("};")
    lines.append("")
    lines.append(
        "inline const std::unordered_map<std::string_view, mtpTypeId> "
        "kSparkTlIds = {"
    )
    for name, type_id, section, constructor, params, result in ordered:
        lines.append("\t{ \"%s\", 0x%08Xu }," % (name, type_id))
    lines.append("};")
    lines.append(_HEADER_EPILOGUE)
    return "\n".join(lines)


# ---------------------------------------------------------------------------
# CLI
# ---------------------------------------------------------------------------

def build_arg_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        description="Generate the Spark MTP typeId -> TL_* name C++ header "
                    "from a Telegram api.tl schema.")
    parser.add_argument(
        "--api-tl", required=True, type=Path,
        help="Path to the api.tl schema file.")
    parser.add_argument(
        "--output", required=True, type=Path,
        help="Path of the generated C++ header to write.")
    return parser


def main(argv=None) -> int:
    args = build_arg_parser().parse_args(argv)
    if not args.api_tl.is_file():
        print("generate_tl_names.py: api.tl not found: %s" % args.api_tl,
              file=sys.stderr)
        return 2
    records = parse_api_tl(args.api_tl)
    if not records:
        print("generate_tl_names.py: no declarations parsed from %s"
              % args.api_tl, file=sys.stderr)
        return 3
    header = render_header(records, args.api_tl)
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(header, encoding="utf-8")

    # Deterministic, human-readable summary to stdout.
    print("generate_tl_names.py: parsed %d declarations from %s"
          % (len(records), args.api_tl.name))
    print("generate_tl_names.py: wrote %s" % args.output)
    for name, type_id, section, constructor, params, result in sorted(
            records, key=lambda r: r[0])[:12]:
        print("  %-34s 0x%08X  (%s)" % (name, type_id, constructor))
    if len(records) > 12:
        print("  ... and %d more" % (len(records) - 12))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
