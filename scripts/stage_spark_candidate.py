from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path
import shutil
import subprocess

ROOT = Path(__file__).resolve().parent.parent


def sha(path):
    value = hashlib.sha256()
    with path.open('rb') as stream:
        for block in iter(lambda: stream.read(1024*1024), b''):
            value.update(block)
    return value.hexdigest()


def main(argv=None):
    parser = argparse.ArgumentParser(description='Stage a new Spark candidate only after verified build; never replace dist/Spark.exe or copy account data.')
    parser.add_argument('--build-dir', type=Path, default=ROOT / '.buildenv/tdesktop/out/SparkWin64')
    parser.add_argument('--destination', type=Path, required=True)
    args = parser.parse_args(argv)
    build = args.build_dir.resolve()
    destination = args.destination.resolve()
    if destination == (ROOT / 'dist').resolve() or destination.exists():
        print('Destination must be a new separate candidate directory; old candidate is preserved.')
        return 2
    if not (build / 'Telegram.exe').is_file():
        print('Built executable is missing; no candidate staged.')
        return 2
    destination.mkdir(parents=True)
    stage_log = ROOT / '.buildenv/native-build/candidate-staging.log'
    command = ['pwsh', '-NoProfile', '-File', str(ROOT / '.buildenv/native-build/package-dist.ps1'),
        '-BuildDir', str(build), '-Dist', str(destination)]
    with stage_log.open('wb') as output:
        staged = subprocess.run(command, stdout=output, stderr=subprocess.STDOUT)
    if staged.returncode:
        print(f'Runtime staging failed; separate partial candidate preserved at {destination}; old dist untouched.')
        return staged.returncode
    runtime = destination / 'spark_runtime'
    python_source = Path(r'C:\Users\abdul\AppData\Local\Programs\Python\Python311')
    python_target = runtime / 'python'
    python_target.mkdir()
    shutil.copytree(python_source / 'Lib', python_target / 'Lib',
        ignore=shutil.ignore_patterns('site-packages', '__pycache__', 'test', 'tests'))
    if (python_source / 'DLLs').is_dir():
        shutil.copytree(python_source / 'DLLs', python_target / 'DLLs')
    for filename in ('python.exe', 'pythonw.exe', 'python311.dll', 'python3.dll', 'LICENSE.txt'):
        if (python_source / filename).is_file():
            shutil.copy2(python_source / filename, python_target / filename)
    sdk = build / 'spark_sdk'
    if not sdk.is_dir():
        sdk = build / 'bin/spark_sdk'
    if not sdk.is_dir():
        sdk = ROOT / '.buildenv/tdesktop/Telegram/SourceFiles/spark/plugins/python_sdk'
    if not (sdk / 'base_plugin.py').is_file():
        print('Required Spark SDK is missing; candidate not accepted.')
        return 2
    if not (runtime / 'spark_sdk').exists():
        shutil.copytree(sdk, runtime / 'spark_sdk', ignore=shutil.ignore_patterns('__pycache__'))
    if not (python_target / 'python.exe').is_file() or not (python_target / 'Lib/encodings/__init__.py').is_file():
        print('Portable CPython runtime is incomplete; candidate not accepted.')
        return 2
    models = ROOT / '.buildenv/models'
    if (models / 'models-verified.json').is_file():
        shutil.copytree(models, runtime / 'models', ignore=shutil.ignore_patterns('*.download'))
    exe = destination / 'Spark.exe'
    if sha(exe) != sha(build / 'Telegram.exe'):
        print('Candidate EXE identity mismatch; not accepted.')
        return 2
    manifest = {'candidate': str(exe), 'bytes': exe.stat().st_size, 'sha256': sha(exe),
        'runtime_files': [{'path': str(p.relative_to(destination)), 'bytes': p.stat().st_size, 'sha256': sha(p)}
            for p in destination.rglob('*') if p.is_file() and p.name not in ('candidate-manifest.json',)]}
    (destination / 'candidate-manifest.json').write_text(json.dumps(manifest, indent=2), encoding='utf-8')
    print(json.dumps({'candidate':str(exe),'bytes':manifest['bytes'],'sha256':manifest['sha256'],
        'old_candidate_preserved':True,'account_data_copied':False,'gui_verified':False},indent=2))
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
