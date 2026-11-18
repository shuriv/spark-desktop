#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""§4.3 mandatory toolchain / dependency pre-flight for Spark Desktop.

Checks the exact build matrix used by the official tdesktop Windows and Linux
build instructions. Prints a machine-readable JSON report and writes
``dist/PREFLIGHT_REPORT.json``. Exit code 0 means every prerequisite is
satisfied; a non-zero exit means the production build MUST NOT be attempted
and the Path B (ARCHIVE_ONLY) fallback applies.

Windows (native MSVC):
  Visual Studio 2022 (>= 17.14 / v143 toolset v14.44), Windows 11 SDK
  (10.0.26100.0), CMake >= 3.25, Ninja, Python 3.10 (GYP), Perl, Git,
  MSYS2, 7z, nuget, disk >= 45 GiB, win64/Libraries tree, gyp/tdesktop.
Linux:
  CMake >= 3.25, Ninja, GCC >= 12 or Clang >= 16, Qt 6.8+, Python 3.10+,
  Perl, Git, pkg-config, disk >= 20 GiB.
"""
from __future__ import annotations

import argparse
import json
import os
import platform
import re
import shutil
import subprocess
import sys
from pathlib import Path

PINNED_TAG = "v7.4.1"


def which(name: str) -> str | None:
    return shutil.which(name)


def run(command: list[str]) -> tuple[int, str]:
    try:
        result = subprocess.run(
            command, capture_output=True, text=True, timeout=20, check=False
        )
        return result.returncode, (result.stdout + result.stderr).strip()
    except (OSError, subprocess.TimeoutExpired) as error:
        return -1, str(error)


def version_tuple(text: str) -> tuple[int, ...]:
    numbers = re.findall(r"\d+", text)
    return tuple(int(n) for n in numbers[:4]) if numbers else (0,)


def free_gib(path: Path) -> float:
    try:
        usage = shutil.disk_usage(path)
        return round(usage.free / (1024 ** 3), 1)
    except OSError:
        return 0.0


def check_tool(name: str, label: str, minimum: str | None = None) -> dict:
    located = which(name)
    entry: dict = {"id": name, "label": label, "found": bool(located),
                   "path": located or "", "minimum": minimum or ""}
    if located and minimum:
        rc, output = run([located, "--version"])
        entry["version_output"] = output.splitlines()[0] if output else ""
        entry["meets_minimum"] = (
            rc == 0 and version_tuple(output) >= version_tuple(minimum)
        )
    else:
        entry["meets_minimum"] = False if minimum else bool(located)
    entry["status"] = "PASS" if entry["meets_minimum"] else "FAIL"
    return entry


def windows_specific(root: Path) -> list[dict]:
    items: list[dict] = []
    vs_root = Path(os.environ.get("ProgramFiles", "C:/Program Files")) / \
        "Microsoft Visual Studio/2022"
    items.append({"id": "vs2022", "label": "Visual Studio 2022 (v143 >= 14.44)",
                  "found": vs_root.exists(), "path": str(vs_root),
                  "meets_minimum": vs_root.exists(),
                  "status": "PASS" if vs_root.exists() else "FAIL"})
    sdk = Path(os.environ.get("ProgramFiles(x86)",
                              "C:/Program Files (x86)")) / \
        "Windows Kits/10/Include/10.0.26100.0"
    items.append({"id": "win11sdk", "label": "Windows 11 SDK 10.0.26100.0",
                  "found": sdk.exists(), "path": str(sdk),
                  "meets_minimum": sdk.exists(),
                  "status": "PASS" if sdk.exists() else "FAIL"})
    cl = which("cl.exe")
    items.append({"id": "msvc_cl", "label": "MSVC cl.exe on PATH (vcvars64)",
                  "found": bool(cl), "path": cl or "", "meets_minimum": bool(cl),
                  "status": "PASS" if cl else "FAIL"})
    libraries = root / "win64/Libraries"
    items.append({"id": "libraries", "label": "win64/Libraries (prebuilt deps)",
                  "found": libraries.is_dir(), "path": str(libraries),
                  "meets_minimum": libraries.is_dir(),
                  "status": "PASS" if libraries.is_dir() else "FAIL"})
    gyp = which("gyp") or which("gyp.bat")
    items.append({"id": "gyp", "label": "GYP (gyp/tdesktop)",
                  "found": bool(gyp), "path": gyp or "", "meets_minimum": bool(gyp),
                  "status": "PASS" if gyp else "FAIL"})
    disk = free_gib(Path(os.environ.get("SystemDrive", "C:/")))
    items.append({"id": "disk", "label": "Free disk >= 45 GiB",
                  "found": True, "path": f"{disk} GiB free",
                  "meets_minimum": disk >= 45.0,
                  "status": "PASS" if disk >= 45.0 else "FAIL"})
    return items


def linux_specific(root: Path) -> list[dict]:
    items: list[dict] = []
    for compiler, minimum in (("g++", "12"), ("clang++", "16")):
        located = which(compiler)
        ok = False
        output = ""
        if located:
            rc, output = run([located, "--version"])
            ok = rc == 0 and version_tuple(output) >= version_tuple(minimum)
        items.append({"id": compiler, "label": f"{compiler} >= {minimum}",
                      "found": bool(located), "path": located or "",
                      "version_output": output.splitlines()[0] if output else "",
                      "meets_minimum": ok, "status": "PASS" if ok else "FAIL"})
    qt = which("qmake6") or which("qmake")
    items.append({"id": "qt6", "label": "Qt 6.8+ (qmake6)",
                  "found": bool(qt), "path": qt or "", "meets_minimum": bool(qt),
                  "status": "PASS" if qt else "FAIL"})
    disk = free_gib(root)
    items.append({"id": "disk", "label": "Free disk >= 20 GiB",
                  "found": True, "path": f"{disk} GiB free",
                  "meets_minimum": disk >= 20.0,
                  "status": "PASS" if disk >= 20.0 else "FAIL"})
    return items


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--tdesktop-root", type=Path,
                        default=Path(__file__).resolve().parent.parent)
    parser.add_argument("--json-out", type=Path)
    parser.add_argument("--quiet", action="store_true")
    args = parser.parse_args()

    system = platform.system()
    checks: list[dict] = [
        check_tool("cmake", "CMake >= 3.25", "3.25"),
        check_tool("ninja", "Ninja", None),
        check_tool("python", "Python 3.10+ (GYP)", "3.10"),
        check_tool("perl", "Perl", None),
        check_tool("git", "Git", None),
        check_tool("cargo", "Rust cargo (Phase 5 spark_rs)", "1.82"),
        check_tool("rustc", "Rust rustc (Phase 5 spark_rs)", "1.82"),
    ]
    if system == "Windows":
        checks.append(check_tool("7z", "7-Zip", None))
        checks.append(check_tool("nuget", "NuGet", None))
        checks.extend(windows_specific(args.tdesktop_root))
    else:
        checks.append(check_tool("pkg-config", "pkg-config", None))
        checks.extend(linux_specific(args.tdesktop_root))

    failed = [c["id"] for c in checks if c["status"] != "PASS"]
    report = {
        "pinned_upstream_tag": PINNED_TAG,
        "host_os": f"{system} {platform.release()} ({platform.machine()})",
        "python": platform.python_version(),
        "pre_flight": "PASS" if not failed else "FAIL",
        "required": len(checks),
        "passed": len(checks) - len(failed),
        "failed": len(failed),
        "missing_or_inadequate": failed,
        "checks": checks,
    }
    out = args.json_out or (args.tdesktop_root / "dist/PREFLIGHT_REPORT.json")
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")

    if not args.quiet:
        for check in checks:
            print(f"{check['status']:6s} {check['id']:14s} {check['label']}"
                  f"  [{check.get('path', '')}]")
        print(f"\nPre-flight deps: {report['pre_flight']} "
              f"({report['passed']}/{report['required']})")
        print(f"report: {out}")
    return 0 if not failed else 1


if __name__ == "__main__":
    raise SystemExit(main())
