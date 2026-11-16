from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parent.parent
REQUIRED = (
    'Spark.exe', 'python311.dll', 'onnxruntime.dll',
    'spark_runtime/python/python.exe',
    'spark_runtime/python/Lib/encodings/__init__.py',
    'spark_runtime/spark_sdk/base_plugin.py',
    'spark_runtime/spark_sdk/client_utils.py',
    'spark_runtime/spark_sdk/ui/settings.py',
    'spark_runtime/models/tokenizer.json',
)


def digest(path: Path):
    value = hashlib.sha256()
    with path.open('rb') as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b''):
            value.update(block)
    return value.hexdigest()


def validate(candidate: Path):
    candidate = candidate.resolve()
    missing = [name for name in REQUIRED if not (candidate / name).is_file()]
    if missing:
        raise ValueError(f'Incomplete runtime: {missing}')
    manifest = json.loads((candidate / 'candidate-manifest.json').read_text(encoding='utf-8'))
    if digest(candidate / 'Spark.exe') != manifest['sha256']:
        raise ValueError('Candidate EXE changed after staging.')
    for record in manifest['runtime_files']:
        path = (candidate / record['path']).resolve()
        if not path.is_relative_to(candidate) or not path.is_file():
            raise ValueError('Missing or unsafe runtime manifest path.')
        if path.stat().st_size != record['bytes'] or digest(path) != record['sha256']:
            raise ValueError(f'Runtime identity changed: {record["path"]}')
    models = json.loads((candidate / 'spark_runtime/models/models-verified.json').read_text(encoding='utf-8'))
    for record in models:
        path = candidate / 'spark_runtime/models' / record['name']
        if not path.is_file() or path.stat().st_size != record['bytes'] or digest(path) != record['sha256']:
            raise ValueError(f'Pinned model identity differs: {record["name"]}')
    python = candidate / 'spark_runtime/python/python.exe'
    command = [str(python), '-I', '-S', '-c',
        'import encodings,json,math,ssl,sqlite3,ctypes; print("PORTABLE_PYTHON_IMPORTS_PASS")']
    with tempfile.TemporaryFile() as stream:
        result = subprocess.run(command, cwd=candidate, stdout=stream, stderr=subprocess.STDOUT, timeout=30)
        stream.seek(0)
        output = stream.read().decode('utf-8', errors='replace')
    if result.returncode or 'PORTABLE_PYTHON_IMPORTS_PASS' not in output:
        raise ValueError('Packaged CPython imports did not pass; no feature acceptance.')
    return {'candidate': str(candidate), 'runtime_files_verified': len(manifest['runtime_files']),
        'model_sha256_verified': len(models), 'portable_python_imports': 'PASS',
        'candidate_sha256': manifest['sha256'], 'real_accounts_used': False,
        'status': 'PASS'}


def main(argv=None):
    parser = argparse.ArgumentParser(description='Verify staged runtime bytes and portable Python; no build, login or account data access.')
    parser.add_argument('candidate', type=Path)
    parser.add_argument('--report', type=Path)
    args = parser.parse_args(argv)
    try:
        report = validate(args.candidate)
    except (OSError, ValueError, KeyError, subprocess.TimeoutExpired) as error:
        print(f'Runtime refused: {error}')
        return 2
    if args.report:
        args.report.parent.mkdir(parents=True, exist_ok=True)
        args.report.write_text(json.dumps(report, indent=2), encoding='utf-8')
    print(json.dumps(report, indent=2))
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
