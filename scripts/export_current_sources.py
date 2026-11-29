from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path, PurePosixPath
import subprocess
import tempfile

from spark_source_assets import ASSET_PREFIX, asset_problems, is_source_asset

ROOT = Path(__file__).resolve().parent.parent
DEFAULT_CHECKOUT = ROOT / '.buildenv/tdesktop'
PREFIXES = ('Telegram/SourceFiles/spark/', 'Telegram/cmake/', 'Telegram/tools/', 'scripts/', ASSET_PREFIX)
EXACT_FILES = ('build_win64_prod.ps1', 'build_linux_prod.sh')
FORBIDDEN_PARTS = {'__pycache__', '.git', 'target', 'out', 'build', 'tdata', 'site-packages', 'private'}
FORBIDDEN_SUFFIXES = {'.exe', '.dll', '.lib', '.obj', '.pdb', '.bin', '.gguf', '.onnx', '.db', '.key', '.pyc'}


def git_bytes(checkout: Path, *arguments: str) -> bytes:
    with tempfile.TemporaryFile() as output, tempfile.TemporaryFile() as errors:
        result = subprocess.run(['git', '-C', str(checkout), *arguments], stdout=output, stderr=errors)
        if result.returncode:
            errors.seek(0)
            raise RuntimeError(f'Git {arguments[0]} failed: {errors.read().decode("utf-8", errors="replace")}')
        output.seek(0)
        return output.read()


def sha(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def safe_relative(relative: str) -> bool:
    path = PurePosixPath(relative)
    return (not path.is_absolute() and '..' not in path.parts
        and not FORBIDDEN_PARTS.intersection(path.parts)
        and path.suffix.lower() not in FORBIDDEN_SUFFIXES)


def secret_values() -> list[bytes]:
    path = ROOT / '.buildenv/private/telegram_api.json'
    if not path.is_file():
        return []
    values = json.loads(path.read_text(encoding='utf-8'))
    return [str(values[key]).encode() for key in ('api_id', 'api_hash') if values.get(key)]


def export(checkout: Path, verify: bool = False) -> dict:
    checkout = checkout.resolve()
    if not (checkout / '.git').exists():
        raise ValueError('The actual upstream Git checkout is required.')
    revision = git_bytes(checkout, 'rev-parse', 'HEAD').decode().strip()
    cmake = checkout / 'cmake'
    cmake_revision = git_bytes(cmake, 'rev-parse', 'HEAD').decode().strip()
    lib_ui = checkout / 'Telegram/lib_ui'
    has_lib_ui = (lib_ui / '.git').exists()
    lib_ui_revision = git_bytes(lib_ui, 'rev-parse', 'HEAD').decode().strip() if has_lib_ui else None
    changed = git_bytes(checkout, 'diff', '--name-only', '--ignore-submodules=all', '-z').decode().split('\0')
    untracked = git_bytes(checkout, 'ls-files', '--others', '--exclude-standard', '-z').decode().split('\0')
    sources = sorted(name for name in untracked
        if name and (name.startswith(PREFIXES) or name in EXACT_FILES) and safe_relative(name))
    secrets = secret_values()
    payloads = {}
    for relative in sources:
        source = (checkout / relative).resolve()
        if not source.is_relative_to(checkout) or not source.is_file():
            raise ValueError(f'Unsafe source: {relative}')
        data = source.read_bytes()
        if is_source_asset(relative):
            if asset_problems(relative, data):
                raise ValueError(f'Invalid Spark source asset rejected: {relative}')
        elif len(data) > 5 * 1024 * 1024 or b'\0' in data:
            raise ValueError(f'Non-source/oversized payload rejected: {relative}')
        payloads['source/' + relative] = data
    payloads['patches/tdesktop-v7.4.1.patch'] = git_bytes(checkout, 'diff', '--binary', '--no-ext-diff', '--ignore-submodules=all', 'HEAD')
    payloads['patches/desktop-app-cmake.patch'] = git_bytes(cmake, 'diff', '--binary', '--no-ext-diff', 'HEAD')
    if has_lib_ui:
        payloads['patches/lib-ui.patch'] = git_bytes(lib_ui, 'diff', '--binary', '--no-ext-diff', 'HEAD')
    for relative, data in payloads.items():
        if any(secret in data for secret in secrets):
            raise ValueError(f'Private API credential found in {relative}; nothing exported.')
    manifest = {
        'format': 1, 'repository': 'https://github.com/telegramdesktop/tdesktop.git',
        'tag': 'v7.4.1', 'revision': revision,
        'cmake_repository': 'https://github.com/desktop-app/cmake_helpers.git',
        'cmake_revision': cmake_revision,
        **({'lib_ui_revision': lib_ui_revision} if lib_ui_revision else {}),
        'tracked_changes': [name for name in changed if name],
        'files': [{'path': name, 'bytes': len(data), 'sha256': sha(data)} for name, data in sorted(payloads.items())],
        'credentials_exported': False, 'build_artifacts_exported': False,
    }
    encoded = (json.dumps(manifest, indent=2) + '\n').encode()
    payloads['upstream.lock.json'] = encoded
    mismatches = []
    updated = []
    for relative, data in payloads.items():
        destination = ROOT / relative
        identical = destination.is_file() and destination.read_bytes() == data
        if verify:
            if not identical:
                mismatches.append(relative)
        elif not identical:
            destination.parent.mkdir(parents=True, exist_ok=True)
            destination.write_bytes(data)
            updated.append(relative)
    result = {'upstream_revision': revision, 'source_files': len(sources), 'tracked_changed_files': len(manifest['tracked_changes']),
        'updated_files': len(updated), 'mismatches': mismatches, 'mode': 'verification' if verify else 'export',
        'secrets_exported': False, 'build_started': False}
    if mismatches:
        raise ValueError(f'Snapshot differs from current checkout: {mismatches}')
    return result


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description='Persist the actual Spark additions and exact upstream diffs without caches or credentials.')
    parser.add_argument('--checkout', type=Path, default=DEFAULT_CHECKOUT)
    parser.add_argument('--verify', action='store_true')
    args = parser.parse_args(argv)
    try:
        result = export(args.checkout, args.verify)
    except (OSError, ValueError, RuntimeError) as error:
        print(f'Snapshot refused: {error}')
        return 2
    print(json.dumps(result, indent=2))
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
