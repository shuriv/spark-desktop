from __future__ import annotations

import argparse
import json
from pathlib import Path, PurePosixPath
import re
import subprocess
import tempfile

from spark_source_assets import asset_problems, is_source_asset

ROOT = Path(__file__).resolve().parent.parent
ALLOWED_ROOTS = {'source', 'scripts', 'patches', 'docs'}
ALLOWED_FILES = {'.gitignore', '.gitattributes', 'AGENTS.md', 'SESSION_CHECKPOINT.md', 'README.md', 'README.ru.md', 'LICENSE', 'upstream.lock.json'}
DOC_IMAGE_SUFFIXES = {'.png', '.jpg', '.jpeg', '.webp'}
FORBIDDEN_PARTS = {'.git', '.audit', '.buildenv', 'dist', 'tdata', 'private', 'target', '__pycache__', 'site-packages', '.venv'}
FORBIDDEN_SUFFIXES = {'.exe', '.dll', '.obj', '.pdb', '.lib', '.bin', '.gguf', '.onnx', '.db', '.pyc', '.key', '.pem'}
TOKEN = re.compile(rb'\b(?:ghp_|github_pat_|sk-)[A-Za-z0-9_\-]{20,}\b')
API_HASH_LITERAL = re.compile(rb'(?i)api[_-]?hash[^\r\n]{0,60}[\"\'][0-9a-f]{32}[\"\']')


def git_data(*arguments: str) -> bytes:
    with tempfile.TemporaryFile() as output, tempfile.TemporaryFile() as errors:
        result = subprocess.run(['git', '-C', str(ROOT), *arguments], stdout=output, stderr=errors)
        if result.returncode:
            raise RuntimeError(f'Git {arguments[0]} failed (exit {result.returncode}); content not printed.')
        output.seek(0)
        return output.read()


def check_path(name: str) -> list[str]:
    path = PurePosixPath(name)
    problems = []
    if path.is_absolute() or '..' in path.parts or not path.parts:
        problems.append('unsafe path')
    elif name not in ALLOWED_FILES and path.parts[0] not in ALLOWED_ROOTS:
        problems.append('outside source-only allowlist')
    if FORBIDDEN_PARTS.intersection(path.parts) or path.suffix.lower() in FORBIDDEN_SUFFIXES:
        problems.append('private/runtime/build artifact path')
    if path.name in {'.env', 'telegram_api.json', 'session.v4.jsonl', 'candidate-manifest.json'} or path.name.startswith('.env.'):
        problems.append('local secret/session file')
    return problems


def check_content(data: bytes, secrets: list[bytes], name: str = '') -> list[str]:
    problems = []
    is_doc_image = (
        name.startswith('docs/assets/')
        and PurePosixPath(name).suffix.lower() in DOC_IMAGE_SUFFIXES
    )
    if is_source_asset(name):
        problems.extend(asset_problems(name, data))
    elif is_doc_image:
        if len(data) > 5 * 1024 * 1024:
            problems.append('larger than source-only limit (5 MiB)')
    else:
        if len(data) > 5 * 1024 * 1024:
            problems.append('larger than source-only limit (5 MiB)')
        if b'\0' in data:
            problems.append('binary content')
    if TOKEN.search(data):
        problems.append('credential token pattern')
    if API_HASH_LITERAL.search(data):
        problems.append('literal Telegram API hash')
    if any(secret and secret in data for secret in secrets):
        problems.append('matches local private developer credential')
    return problems


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description='Fail closed on staged secrets or oversized/runtime files; print paths only, never secret values.')
    parser.add_argument('--report', type=Path)
    args = parser.parse_args(argv)
    credentials = ROOT / '.buildenv/private/telegram_api.json'
    secrets = []
    if credentials.is_file():
        values = json.loads(credentials.read_text(encoding='utf-8'))
        secrets = [str(values[key]).encode() for key in ('api_id', 'api_hash') if values.get(key)]
    names = [name for name in git_data('diff', '--cached', '--name-only', '--diff-filter=ACMR', '-z').decode().split('\0') if name]
    problems = []
    total_bytes = 0
    for name in names:
        data = git_data('show', ':' + name)
        total_bytes += len(data)
        failures = check_path(name) + check_content(data, secrets, name)
        if failures:
            problems.append({'path': name, 'reasons': failures})
    report = {'staged_files_checked': len(names), 'bytes_checked': total_bytes, 'problems': problems,
        'secret_values_disclosed': False, 'status': 'PASS' if not problems else 'FAIL'}
    if args.report:
        args.report.parent.mkdir(parents=True, exist_ok=True)
        args.report.write_text(json.dumps(report, indent=2) + '\n', encoding='utf-8')
    print(json.dumps(report, indent=2))
    return 2 if problems else 0


if __name__ == '__main__':
    raise SystemExit(main())
