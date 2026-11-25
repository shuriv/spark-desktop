from __future__ import annotations

import argparse
import contextlib
from datetime import datetime, timezone
import json
import os
from pathlib import Path
import re
import struct
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parent.parent
DEFAULT_BUILD = ROOT / '.buildenv/tdesktop/out/SparkWin64'


def read_cache(text: str) -> dict[str, str]:
    values = {}
    for line in text.splitlines():
        if line.startswith(('#', '//')) or '=' not in line or ':' not in line.split('=', 1)[0]:
            continue
        key, value = line.split('=', 1)
        values[key.split(':', 1)[0]] = value
    return values


def inspect_deps(raw: bytes) -> dict:
    result = {'status': 'VALID', 'bytes': len(raw), 'paths': 0, 'records': 0, 'fault': None}
    def fail(offset, reason):
        result.update(status='CORRUPT', fault={'offset': offset, 'reason': reason})
        return result
    if len(raw) < 16 or raw[:12] != b'# ninjadeps\n' or struct.unpack_from('<I', raw, 12)[0] != 4:
        return fail(0, 'invalid dependency log signature/version')
    pos = 16
    paths = 0
    while pos < len(raw):
        start = pos
        if pos + 4 > len(raw):
            return fail(start, 'incomplete record size')
        word = struct.unpack_from('<I', raw, pos)[0]
        size = word & 0x7fffffff
        is_deps = bool(word & 0x80000000)
        pos += 4
        if size > (1 << 19) - 1 or size % 4 or size < 4 or pos + size > len(raw):
            return fail(start, 'invalid/incomplete dependency log record')
        if is_deps:
            if size < 12:
                return fail(start, 'dependency record too short')
            node = struct.unpack_from('<I', raw, pos)[0]
            if node >= paths:
                return fail(start, 'output references unknown path')
            for offset in range(pos + 12, pos + size, 4):
                if struct.unpack_from('<I', raw, offset)[0] >= paths:
                    return fail(start, 'dependency references unknown path')
            result['records'] += 1
        else:
            if size <= 4:
                return fail(start, 'empty path record')
            checksum = struct.unpack_from('<I', raw, pos + size - 4)[0]
            if checksum != ((~paths) & 0xffffffff):
                return fail(start, 'path checksum mismatch (concurrent Ninja writers)')
            paths += 1
            result['paths'] = paths
        pos += size
    return result


def api_problems(api_id: str, api_hash: str) -> list[str]:
    problems = []
    if not api_id.isdecimal() or not 0 < int(api_id) <= 2147483647:
        problems.append('TDESKTOP_API_ID must be a positive 32-bit integer')
    elif int(api_id) == 17349:
        problems.append('TDESKTOP_API_ID=17349 is upstream TEST ONLY, not a release credential')
    if not re.fullmatch(r'[0-9a-fA-F]{32}', api_hash):
        problems.append(f'TDESKTOP_API_HASH must contain exactly 32 hex characters (length={len(api_hash)})')
    return problems


def resolve_cached_tool(value: str, default_name: str, fallbacks: tuple[str, ...]) -> str:
    candidate = value or default_name
    path = Path(candidate)
    if path.is_absolute() and not path.is_file():
        for fb in fallbacks:
            if Path(fb).is_file():
                return fb
    return candidate


def inspect_build(build: Path) -> dict:
    cache_file = build / 'CMakeCache.txt'
    graph_file = build / 'build.ninja'
    report = {'build_dir': str(build), 'jobs': 2, 'mode': 'inspection-only', 'blockers': []}
    if not cache_file.is_file() or not graph_file.is_file():
        report['blockers'].append('configured Ninja build tree not found; no automatic configure is allowed')
        return report
    cache = read_cache(cache_file.read_text(encoding='utf-8'))
    graph = graph_file.read_text(encoding='utf-8')
    api_id = cache.get('TDESKTOP_API_ID', '')
    api_hash = cache.get('TDESKTOP_API_HASH', '')
    report['api_hash_length'] = len(api_hash)
    report['blockers'].extend(api_problems(api_id, api_hash))
    report['force_link'] = bool(re.search(r'/FORCE(?::[A-Za-z]+)?(?:\s|$)', graph, re.I))
    if report['force_link']:
        report['blockers'].append('/FORCE linker workaround is present; fix Rust/CRT composition instead of relinking again')
    report['lto'] = cache.get('DESKTOP_APP_ENABLE_LTO', 'UNKNOWN')
    if report['lto'].upper() == 'ON':
        report['blockers'].append('LTO must be OFF for local development builds')
    deps_file = build / '.ninja_deps'
    report['dependency_log'] = inspect_deps(deps_file.read_bytes()) if deps_file.is_file() else {'status': 'MISSING'}
    if report['dependency_log']['status'] != 'VALID':
        report['blockers'].append('dependency log is missing/corrupt; do not enter an automatic rebuild loop')
    report['cmake'] = resolve_cached_tool(
        cache.get('CMAKE_COMMAND', 'cmake'),
        'cmake',
        (
            'C:/BuildTools/Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/cmake.exe',
            'C:/Program Files/Microsoft Visual Studio/18/Insiders/Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/cmake.exe',
        ),
    )
    report['ninja'] = resolve_cached_tool(
        cache.get('CMAKE_MAKE_PROGRAM', 'ninja'),
        'ninja',
        (
            str((ROOT / '.buildenv/toolchain/ninja113/bin/ninja.exe').resolve()).replace('\\', '/'),
            'C:/BuildTools/Common7/IDE/CommonExtensions/Microsoft/CMake/Ninja/ninja.exe',
            'C:/Program Files/Microsoft Visual Studio/18/Insiders/Common7/IDE/CommonExtensions/Microsoft/CMake/Ninja/ninja.exe',
        ),
    )
    return report


@contextlib.contextmanager
def build_lock(path: Path):
    path.parent.mkdir(parents=True, exist_ok=True)
    handle = path.open('a+b')
    if handle.seek(0, os.SEEK_END) == 0:
        handle.write(b'\0')
        handle.flush()
    handle.seek(0)
    acquired = False
    try:
        if os.name == 'nt':
            import msvcrt
            msvcrt.locking(handle.fileno(), msvcrt.LK_NBLCK, 1)
        else:
            import fcntl
            fcntl.flock(handle.fileno(), fcntl.LOCK_EX | fcntl.LOCK_NB)
        acquired = True
        yield
    finally:
        if acquired:
            handle.seek(0)
            if os.name == 'nt':
                msvcrt.locking(handle.fileno(), msvcrt.LK_UNLCK, 1)
            else:
                fcntl.flock(handle.fileno(), fcntl.LOCK_UN)
        handle.close()


def count_objects(plan: str) -> int:
    return len(re.findall(r'^\[\d+/\d+\] Building (?:CXX|C) object ', plan, re.M))


def one_build_command(cmake: str, build: Path, jobs: int) -> list[str]:
    return [cmake, '--build', str(build), '--parallel', str(jobs), '--target', 'Telegram', '--', '-k', '1']


def other_ninja_processes() -> bool:
    if os.name != 'nt':
        return False
    command = "@(Get-CimInstance Win32_Process -Filter \"Name='ninja.exe'\").Count"
    with tempfile.TemporaryFile(mode='w+b') as output:
        result = subprocess.run(['pwsh', '-NoProfile', '-Command', command], stdout=output, stderr=subprocess.STDOUT, timeout=15)
        output.seek(0)
        text = output.read().decode('utf-8', errors='replace').strip()
    if result.returncode or not text.isdecimal():
        raise RuntimeError('cannot verify Ninja process ownership; refusing to start a build')
    return int(text) > 0


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description='Inspect Spark by default; explicit --build runs one bounded, locked build, never configure/clean/retry.')
    parser.add_argument('--build-dir', type=Path, default=DEFAULT_BUILD)
    parser.add_argument('--jobs', type=int, choices=(1, 2), default=2)
    parser.add_argument('--build', action='store_true')
    parser.add_argument('--allow-large-build', action='store_true', help='explicitly allow a planned build above 100 object compilations')
    args = parser.parse_args(argv)
    build = args.build_dir.resolve()
    report = inspect_build(build)
    report['jobs'] = args.jobs
    print(json.dumps(report, ensure_ascii=False, indent=2))
    if not args.build:
        print('No compiler, linker, Cargo or CMake configure was started.')
        return 0
    if build != DEFAULT_BUILD.resolve():
        print('Refusing to build an unreviewed tree.')
        return 2
    if report['blockers']:
        print('Build refused: resolve the listed blockers; no retries were started.')
        return 2
    try:
        with build_lock(build / '.spark-build.lock'):
            if other_ninja_processes():
                print('Another Ninja process exists; refusing concurrent unmanaged writers. No process was stopped.')
                return 2
            logs = ROOT / '.buildenv/native-build'
            logs.mkdir(parents=True, exist_ok=True)
            stamp = datetime.now(timezone.utc).strftime('%Y%m%dT%H%M%S%fZ')
            plan_log = logs / f'guard-plan-{stamp}.log'
            with tempfile.TemporaryDirectory(prefix='spark_guard_plan_') as scratch:
                manifest = Path(scratch).resolve() / 'probe.ninja'
                manifest.write_bytes((build / 'build.ninja').read_bytes())
                with plan_log.open('wb') as stream:
                    probe = subprocess.run([report['ninja'], '-C', str(build), '-f', str(manifest), '-n', '-d', 'explain', 'Telegram'], stdout=stream, stderr=subprocess.STDOUT, timeout=60)
            if probe.returncode:
                print(f'Dry-run failed; inspect {plan_log}. No build was started.')
                return probe.returncode
            plan = plan_log.read_text(encoding='utf-8', errors='replace')
            objects = count_objects(plan)
            if 'premature end of file' in plan or (objects > 100 and not args.allow_large_build):
                print(f'Build refused: plan contains {objects} object compilations or corrupt dependency metadata. Inspect {plan_log}.')
                return 2
            log = logs / f'guard-build-{stamp}.log'
            environment = dict(os.environ, CARGO_BUILD_JOBS='1', CMAKE_BUILD_PARALLEL_LEVEL=str(args.jobs))
            print(f'Running one build with {args.jobs} jobs; log: {log}')
            with log.open('wb') as stream:
                result = subprocess.run(one_build_command(report['cmake'], build, args.jobs), stdout=stream, stderr=subprocess.STDOUT, env=environment)
            print(f'Build exit={result.returncode}. No automatic retry or packaging was performed.')
            return result.returncode
    except (OSError, RuntimeError, subprocess.TimeoutExpired) as error:
        print(f'Build refused/interrupted: {error}. No automatic retry was started.')
        return 2


if __name__ == '__main__':
    raise SystemExit(main())
