from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path, PurePosixPath
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parent.parent


def git(checkout: Path, *arguments: str) -> bytes:
    with tempfile.TemporaryFile() as output:
        result = subprocess.run(['git', '-C', str(checkout), *arguments], stdout=output, stderr=subprocess.STDOUT)
        if result.returncode:
            raise ValueError(f'Git {arguments[0]} failed (exit {result.returncode}); no automatic recovery.')
        output.seek(0)
        return output.read()


def validate_manifest(root: Path) -> dict:
    manifest = json.loads((root / 'upstream.lock.json').read_text(encoding='utf-8'))
    if manifest.get('format') != 1:
        raise ValueError('Unsupported snapshot format.')
    seen = set()
    for record in manifest['files']:
        relative = record['path']
        path = PurePosixPath(relative)
        if path.is_absolute() or '..' in path.parts or relative in seen:
            raise ValueError('Unsafe or duplicate manifest path.')
        if path.parts[0] not in {'source', 'patches'} or '.git' in path.parts:
            raise ValueError('Manifest path is outside source/patches.')
        seen.add(relative)
        actual = (root / relative).resolve()
        if not actual.is_relative_to(root.resolve()) or not actual.is_file():
            raise ValueError(f'Missing or unsafe snapshot file: {relative}')
        data = actual.read_bytes()
        if len(data) != record['bytes'] or hashlib.sha256(data).hexdigest() != record['sha256']:
            raise ValueError(f'Snapshot checksum mismatch: {relative}')
    return manifest


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description='Verify a source snapshot by default; --apply only accepts a clean, exact pinned upstream checkout.')
    parser.add_argument('--checkout', type=Path, default=ROOT / '.buildenv/tdesktop')
    parser.add_argument('--apply', action='store_true')
    args = parser.parse_args(argv)
    try:
        manifest = validate_manifest(ROOT)
        if not args.apply:
            print(json.dumps({'snapshot': 'VERIFIED', 'files': len(manifest['files']), 'checkout_modified': False}, indent=2))
            return 0
        checkout = args.checkout.resolve()
        cmake = checkout / 'cmake'
        for repo, revision in ((checkout, manifest['revision']), (cmake, manifest['cmake_revision'])):
            if git(repo, 'rev-parse', 'HEAD').decode().strip() != revision:
                raise ValueError('Upstream revision differs from the pinned snapshot.')
            if git(repo, 'status', '--porcelain', '--untracked-files=normal').strip():
                raise ValueError('Checkout is not clean; existing edits will never be overwritten.')
        for repo, patch in ((checkout, ROOT / 'patches/tdesktop-v7.4.1.patch'), (cmake, ROOT / 'patches/desktop-app-cmake.patch')):
            if patch.stat().st_size:
                git(repo, 'apply', '--check', str(patch))
        for record in manifest['files']:
            if record['path'].startswith('source/'):
                destination = (checkout / record['path'][len('source/'):]).resolve()
                if not destination.is_relative_to(checkout) or destination.exists():
                    raise ValueError('An added source collides with existing data; refusing apply.')
        for repo, patch in ((checkout, ROOT / 'patches/tdesktop-v7.4.1.patch'), (cmake, ROOT / 'patches/desktop-app-cmake.patch')):
            if patch.stat().st_size:
                git(repo, 'apply', str(patch))
        for record in manifest['files']:
            if record['path'].startswith('source/'):
                destination = checkout / record['path'][len('source/'):]
                destination.parent.mkdir(parents=True, exist_ok=True)
                shutil.copy2(ROOT / record['path'], destination)
        print(json.dumps({'snapshot': 'APPLIED', 'checkout': str(checkout), 'build_started': False}, indent=2))
        return 0
    except (OSError, ValueError, KeyError) as error:
        print(f'Snapshot refused: {error}')
        return 2


if __name__ == '__main__':
    raise SystemExit(main())
