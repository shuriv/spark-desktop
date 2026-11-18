"""Spark Desktop - pure-Python safe YAML parser.

Supports the YAML subset used by exteraGram / Elyx / EAF plugin manifests and
locale files (``refmap.yml``, ``metainfo.yml``, ``meta.yml``, ``strings_*.yml``):
nested mappings, block sequences, flow lists/dicts, quoted and unquoted scalars,
literal/folded multiline blocks (``|`` / ``>``), booleans, null, ints/floats,
and comments.
"""

from __future__ import annotations

import json as _json
import re as _re


class YAMLError(Exception):
    """Raised when YAML input cannot be parsed."""


_HEX4_RE = _re.compile(r"^[0-9a-fA-F]{4}$")
_INT_RE = _re.compile(r"^[+-]?(?:0|[1-9][0-9_]*)$")
_FLOAT_RE = _re.compile(
    r"^[+-]?(?:[0-9][0-9_]*\.[0-9_]*(?:[eE][+-]?[0-9]+)?|[0-9]+[eE][+-]?[0-9]+)$"
)


def _strip_comment(line: str) -> str:
    in_single = False
    in_double = False
    escaped = False
    for idx, ch in enumerate(line):
        if escaped:
            escaped = False
            continue
        if in_double:
            if ch == "\\":
                escaped = True
            elif ch == '"':
                in_double = False
            continue
        if in_single:
            if ch == "'":
                in_single = False
            continue
        if ch == "'":
            in_single = True
        elif ch == '"':
            in_double = True
        elif ch == "#" and (idx == 0 or line[idx - 1].isspace()):
            return line[:idx].rstrip()
    return line.rstrip()


def _unescape_double_quoted(text: str) -> str:
    out = []
    i = 0
    n = len(text)
    escapes = {
        "n": "\n",
        "r": "\r",
        "t": "\t",
        "b": "\b",
        "f": "\f",
        "\\": "\\",
        '"': '"',
        "/": "/",
        "0": "\0",
        " ": " ",
    }
    while i < n:
        ch = text[i]
        if ch == "\\" and i + 1 < n:
            nxt = text[i + 1]
            if nxt in escapes:
                out.append(escapes[nxt])
                i += 2
                continue
            if nxt == "u" and i + 5 < n and _HEX4_RE.match(text[i + 2 : i + 6]):
                out.append(chr(int(text[i + 2 : i + 6], 16)))
                i += 6
                continue
            if nxt == "x" and i + 3 < n:
                try:
                    out.append(chr(int(text[i + 2 : i + 4], 16)))
                    i += 4
                    continue
                except ValueError:
                    pass
        out.append(ch)
        i += 1
    return "".join(out)


def _split_flow(inner: str, sep: str = ",") -> list[str]:
    parts = []
    buf = []
    depth_sq = 0
    depth_cu = 0
    in_single = False
    in_double = False
    escaped = False
    for ch in inner:
        if escaped:
            buf.append(ch)
            escaped = False
            continue
        if in_double:
            buf.append(ch)
            if ch == "\\":
                escaped = True
            elif ch == '"':
                in_double = False
            continue
        if in_single:
            buf.append(ch)
            if ch == "'":
                in_single = False
            continue
        if ch == '"':
            in_double = True
        elif ch == "'":
            in_single = True
        elif ch == "[":
            depth_sq += 1
        elif ch == "]":
            depth_sq = max(0, depth_sq - 1)
        elif ch == "{":
            depth_cu += 1
        elif ch == "}":
            depth_cu = max(0, depth_cu - 1)
        elif ch == sep and depth_sq == 0 and depth_cu == 0:
            part = "".join(buf).strip()
            if part:
                parts.append(part)
            buf = []
            continue
        buf.append(ch)
    tail = "".join(buf).strip()
    if tail:
        parts.append(tail)
    return parts


def _find_key_colon(line: str) -> int:
    in_single = False
    in_double = False
    escaped = False
    depth_sq = 0
    depth_cu = 0
    for idx, ch in enumerate(line):
        if escaped:
            escaped = False
            continue
        if in_double:
            if ch == "\\":
                escaped = True
            elif ch == '"':
                in_double = False
            continue
        if in_single:
            if ch == "'":
                in_single = False
            continue
        if ch == '"':
            in_double = True
        elif ch == "'":
            in_single = True
        elif ch == "[":
            depth_sq += 1
        elif ch == "]":
            depth_sq = max(0, depth_sq - 1)
        elif ch == "{":
            depth_cu += 1
        elif ch == "}":
            depth_cu = max(0, depth_cu - 1)
        elif ch == ":" and depth_sq == 0 and depth_cu == 0:
            if idx + 1 == len(line) or line[idx + 1].isspace():
                return idx
    return -1


def _parse_scalar(raw: str):
    text = raw.strip()
    if not text:
        return None
    if text[0] == '"' and len(text) >= 2 and text[-1] == '"':
        return _unescape_double_quoted(text[1:-1])
    if text[0] == "'" and len(text) >= 2 and text[-1] == "'":
        return text[1:-1].replace("''", "'")
    if text.startswith("[") and text.endswith("]"):
        inner = text[1:-1].strip()
        if not inner:
            return []
        return [_parse_scalar(item) for item in _split_flow(inner, ",")]
    if text.startswith("{") and text.endswith("}"):
        inner = text[1:-1].strip()
        if not inner:
            return {}
        if ":" in inner:
            out = {}
            for item in _split_flow(inner, ","):
                colon = _find_key_colon(item)
                if colon < 0:
                    colon = item.find(":")
                if colon >= 0:
                    k = _parse_scalar(item[:colon])
                    v = _parse_scalar(item[colon + 1 :])
                    out[k] = v
            return out
        return text

    lowered = text.lower()
    if lowered in ("null", "~"):
        return None
    if lowered == "true":
        return True
    if lowered == "false":
        return False
    if _INT_RE.match(text):
        try:
            return int(text.replace("_", ""))
        except ValueError:
            pass
    if _FLOAT_RE.match(text):
        try:
            return float(text.replace("_", ""))
        except ValueError:
            pass
    return text


def _collect_block_scalar(lines: list[tuple[int, str]], index: int,
                          parent_indent: int, style: str) -> tuple[str, int]:
    chomp = ""
    if len(style) > 1 and style[1] in ("-", "+"):
        chomp = style[1]
    fold = style[0] == ">"

    block_lines: list[tuple[int, str]] = []
    block_indent: int | None = None
    i = index
    while i < len(lines):
        indent, raw_line = lines[i]
        stripped = raw_line.strip()
        if not stripped:
            block_lines.append((indent, ""))
            i += 1
            continue
        if indent <= parent_indent:
            break
        if block_indent is None:
            block_indent = indent
        if indent < block_indent:
            break
        block_lines.append((indent, raw_line[block_indent:]))
        i += 1

    while block_lines and block_lines[-1][1] == "":
        if chomp == "+":
            break
        block_lines.pop()

    if not block_lines:
        return ("", i)

    if fold:
        paragraphs: list[str] = []
        buf: list[str] = []
        for _, txt in block_lines:
            if txt == "":
                if buf:
                    paragraphs.append(" ".join(buf))
                    buf = []
                else:
                    paragraphs.append("")
            else:
                buf.append(txt)
        if buf:
            paragraphs.append(" ".join(buf))
        text = "\n".join(paragraphs)
    else:
        text = "\n".join(txt for _, txt in block_lines)

    if chomp != "-":
        text += "\n"
    return (text, i)


def _parse_block(lines: list[tuple[int, str]], index: int,
                 expected_indent: int):
    n = len(lines)
    while index < n and not lines[index][1].strip():
        index += 1
    if index >= n:
        return (None, index)

    first_indent, first_content = lines[index]
    first_trimmed = first_content.lstrip()
    if first_trimmed.startswith("- ") or first_trimmed == "-":
        items = []
        while index < n:
            indent, raw = lines[index]
            trimmed = raw.strip()
            if not trimmed:
                index += 1
                continue
            if indent < expected_indent:
                break
            if indent != expected_indent:
                break
            if not (trimmed.startswith("- ") or trimmed == "-"):
                break
            after = trimmed[1:].strip()
            index += 1
            if not after:
                val, index = _parse_block(lines, index, indent + 1)
                items.append(val)
                continue
            colon = _find_key_colon(after)
            if colon >= 0:
                key = _parse_scalar(after[:colon])
                rest = after[colon + 1 :].strip()
                item_indent = indent + 2
                item_dict = {}
                if rest in ("|", "|-", "|+", ">", ">-", ">+"):
                    val, index = _collect_block_scalar(lines, index, indent, rest)
                    item_dict[key] = val
                elif rest:
                    item_dict[key] = _parse_scalar(rest)
                else:
                    nested, index = _parse_block(lines, index, item_indent)
                    item_dict[key] = nested
                while index < n:
                    ni, nraw = lines[index]
                    ntrim = nraw.strip()
                    if not ntrim:
                        index += 1
                        continue
                    if ni <= indent:
                        break
                    if ntrim.startswith("- ") or ntrim == "-":
                        break
                    ncolon = _find_key_colon(ntrim)
                    if ncolon < 0:
                        break
                    nk = _parse_scalar(ntrim[:ncolon])
                    nrest = ntrim[ncolon + 1 :].strip()
                    index += 1
                    if nrest in ("|", "|-", "|+", ">", ">-", ">+"):
                        item_dict[nk], index = _collect_block_scalar(
                            lines, index, ni, nrest)
                    elif nrest:
                        item_dict[nk] = _parse_scalar(nrest)
                    else:
                        item_dict[nk], index = _parse_block(lines, index, ni + 1)
                items.append(item_dict)
            else:
                items.append(_parse_scalar(after))
        return (items, index)

    mapping = {}
    while index < n:
        indent, raw = lines[index]
        trimmed = raw.strip()
        if not trimmed:
            index += 1
            continue
        if indent < expected_indent:
            break
        if trimmed.startswith("- ") or trimmed == "-":
            break
        colon = _find_key_colon(trimmed)
        if colon < 0:
            if not mapping:
                index += 1
                return (_parse_scalar(trimmed), index)
            break
        key = _parse_scalar(trimmed[:colon])
        rest = trimmed[colon + 1 :].strip()
        index += 1
        if rest in ("|", "|-", "|+", ">", ">-", ">+"):
            val, index = _collect_block_scalar(lines, index, indent, rest)
            mapping[key] = val
        elif rest:
            mapping[key] = _parse_scalar(rest)
        else:
            peek = index
            while peek < n and not lines[peek][1].strip():
                peek += 1
            if peek < n and (
                lines[peek][0] > indent
                or (
                    lines[peek][0] == indent
                    and (
                        lines[peek][1].strip().startswith("- ")
                        or lines[peek][1].strip() == "-"
                    )
                )
            ):
                val, index = _parse_block(lines, peek, lines[peek][0])
                mapping[key] = val
            else:
                mapping[key] = None
    return (mapping, index)


def safe_load(stream):
    """Parse a YAML string or file-like object into Python values."""
    if stream is None:
        return None
    if hasattr(stream, "read"):
        raw = stream.read()
    else:
        raw = stream
    if isinstance(raw, (bytes, bytearray)):
        raw = bytes(raw).decode("utf-8", errors="replace")
    if not isinstance(raw, str):
        raise YAMLError("Expected str, bytes, or readable stream")

    text = raw.lstrip("\ufeff")
    stripped_all = text.strip()
    if not stripped_all:
        return None

    if stripped_all.startswith("{") or stripped_all.startswith("["):
        try:
            return _json.loads(stripped_all)
        except Exception:
            pass

    prepared: list[tuple[int, str]] = []
    for raw_line in text.splitlines():
        if raw_line.strip() in ("---", "..."):
            continue
        cleaned = _strip_comment(raw_line)
        if not cleaned.strip():
            prepared.append((0, ""))
            continue
        indent = len(cleaned) - len(cleaned.lstrip(" "))
        prepared.append((indent, cleaned))

    idx = 0
    while idx < len(prepared) and not prepared[idx][1].strip():
        idx += 1
    if idx >= len(prepared):
        return None

    result, _ = _parse_block(prepared, idx, prepared[idx][0])
    return result


def load(stream, Loader=None):
    """Alias for :func:`safe_load`."""
    return safe_load(stream)


__all__ = ["YAMLError", "safe_load", "load"]
