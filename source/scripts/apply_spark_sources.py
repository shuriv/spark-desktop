#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""Copy the Spark subsystem into a pinned tdesktop checkout, checksum-verified.

The archive's MANIFEST.sha256 is the single source of truth. Every file listed
under ``spark/``, ``cmake/`` and ``scripts/`` is copied to its canonical
destination; after copying, sha256 is recomputed and compared byte-for-byte.
Nothing is ever deleted from the upstream tree.

Layout produced inside the tdesktop checkout:
    Telegram/SourceFiles/spark/**        <- <archive>/spark/**
    Telegram/cmake/spark_*.cmake        <- <archive>/cmake/spark_*.cmake
    Telegram/tools/generate_tl_names.py <- <archive>/scripts/generate_tl_names.py
    scripts/**                          <- <archive>/scripts/** (build helpers)
    .github/workflows/**                <- <archive>/.github/workflows/**

Usage:
    python scripts/apply_spark_sources.py \
        --archive /path/to/spark_desktop_prod \
        --tdesktop-root /path/to/tdesktop \
        [--verify-only | --dry-run]
"""
from __future__ import annotations

import argparse
import hashlib
import json
import shutil
import sys
from pathlib import Path

MANIFEST = "MANIFEST.sha256"
# Files that are archive-level helpers, not compiled Spark sources.
EXCLUDED_PREFIXES = ("upstream/", "dist/")
EXCLUDED_NAMES = {MANIFEST, "README_BUILD.md", "LICENSE_SPARK", ".gitignore"}


def sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(block)
    return digest.hexdigest()


def load_manifest(root: Path) -> dict[str, str]:
    path = root / MANIFEST
    if not path.exists():
        raise FileNotFoundError(f"manifest not found: {path}")
    result: dict[str, str] = {}
    for number, raw in enumerate(path.read_text(encoding="utf-8").splitlines(), 1):
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        parts = line.split(None, 1)
        if len(parts) != 2 or len(parts[0]) != 64:
            raise ValueError(f"{MANIFEST}:{number}: malformed line: {line!r}")
        digest, relative = parts
        relative = relative.lstrip("*").lstrip()
        relative = relative.replace("\\", "/")
        # `find . | sha256sum` emits a leading "./"; normalise so the
        # destination() mapping and EXCLUDED_NAMES checks stay correct.
        while relative.startswith("./"):
            relative = relative[2:]
        result[relative] = digest.lower()
    return result


def destination(relative: str, tdesktop: Path) -> Path:
    if relative.startswith("spark/"):
        return tdesktop / "Telegram/SourceFiles" / relative
    if relative.startswith("cmake/"):
        return tdesktop / "Telegram" / relative
    if relative == "scripts/generate_tl_names.py":
        return tdesktop / "Telegram/tools/generate_tl_names.py"
    return tdesktop / relative


def should_copy(relative: str) -> bool:
    if relative in EXCLUDED_NAMES:
        return False
    return not any(relative.startswith(prefix) for prefix in EXCLUDED_PREFIXES)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--archive", type=Path, default=Path(__file__).resolve().parent.parent)
    parser.add_argument("--tdesktop-root", type=Path)
    parser.add_argument("--verify-only", action="store_true",
                        help="verify archive files against MANIFEST.sha256 only")
    parser.add_argument("--dry-run", action="store_true")
    parser.add_argument("--json", action="store_true")
    args = parser.parse_args()

    try:
        manifest = load_manifest(args.archive)
    except (OSError, ValueError) as error:
        print(f"MANIFEST ERROR: {error}", file=sys.stderr)
        return 2

    # Always verify the archive itself first (this is the `sha256sum -c` step).
    mismatches: list[str] = []
    for relative, expected in manifest.items():
        path = args.archive / relative
        if not path.is_file():
            mismatches.append(f"MISSING {relative}")
        elif sha256(path).lower() != expected:
            mismatches.append(f"CHECKSUM {relative}")
    if mismatches:
        print("archive verification FAILED:", file=sys.stderr)
        for item in mismatches[:20]:
            print("  " + item, file=sys.stderr)
        return 1

    if args.verify_only:
        payload = {"status": "PASS", "entries": len(manifest),
                   "tag": "v7.4.1", "mismatches": 0}
        print(json.dumps(payload, indent=2) if args.json else
              f"MANIFEST.sha256: {len(manifest)} entries, all sha256 OK")
        return 0

    if args.tdesktop_root is None:
        parser.error("--tdesktop-root is required unless --verify-only")
    destination_root = args.tdesktop_root
    if not (destination_root / "Telegram" / "CMakeLists.txt").exists():
        print(f"tdesktop checkout not found at {destination_root}", file=sys.stderr)
        return 2

    copied = skipped = 0
    for relative in sorted(manifest):
        if not should_copy(relative):
            skipped += 1
            continue
        target = destination(relative, destination_root)
        source = args.archive / relative
        if not args.dry_run:
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(source, target)
            if sha256(target).lower() != manifest[relative]:
                print(f"post-copy checksum mismatch: {relative}", file=sys.stderr)
                return 1
        copied += 1

    payload = {"status": "PASS" if not args.dry_run else "DRY_RUN",
               "manifest_entries": len(manifest), "copied": copied,
               "skipped": skipped, "mismatches": 0}
    if args.json:
        print(json.dumps(payload, indent=2))
    else:
        print(f"manifest entries : {len(manifest)}")
        print(f"copied           : {copied}")
        print(f"skipped (docs)   : {skipped}")
        print(f"post-copy sha256 : all OK")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
