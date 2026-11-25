from __future__ import annotations

import argparse
import json
import os
from pathlib import Path
import re
import subprocess
import sys

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'scripts'))
from spark_build_guard import build_lock, read_cache, resolve_cached_tool


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description='Configure the existing Spark tree once using local private credentials; never build, clean or log secrets.')
    parser.add_argument('--build-dir', type=Path, default=ROOT / '.buildenv/tdesktop/out/SparkWin64')
    parser.add_argument('--credentials', type=Path, default=ROOT / '.buildenv/private/telegram_api.json')
    args = parser.parse_args(argv)
    build = args.build_dir.resolve()
    values = json.loads(args.credentials.read_text(encoding='utf-8'))
    api_id = values.get('api_id')
    api_hash = values.get('api_hash', '')
    if not isinstance(api_id, int) or not 0 < api_id < 2147483648 or not re.fullmatch('[0-9a-fA-F]{32}', api_hash):
        print('Credential format is invalid; no configure was started.')
        return 2
    cache = read_cache((build / 'CMakeCache.txt').read_text(encoding='utf-8'))
    cmake = resolve_cached_tool(
        cache.get('CMAKE_COMMAND', 'cmake'),
        'cmake',
        (
            'C:/BuildTools/Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/cmake.exe',
            'C:/Program Files/Microsoft Visual Studio/18/Insiders/Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/cmake.exe',
        ),
    )
    ninja = resolve_cached_tool(
        cache.get('CMAKE_MAKE_PROGRAM', 'ninja'),
        'ninja',
        (
            str((ROOT / '.buildenv/toolchain/ninja113/bin/ninja.exe').resolve()).replace('\\', '/'),
            'C:/BuildTools/Common7/IDE/CommonExtensions/Microsoft/CMake/Ninja/ninja.exe',
            'C:/Program Files/Microsoft Visual Studio/18/Insiders/Common7/IDE/CommonExtensions/Microsoft/CMake/Ninja/ninja.exe',
        ),
    )
    source = Path(cache['CMAKE_HOME_DIRECTORY']).resolve()
    expected = (ROOT / '.buildenv/tdesktop').resolve()
    if source != expected:
        print('Unreviewed source tree; refusing configure.')
        return 2
    log = ROOT / '.buildenv/native-build/implementation-configure.log'
    environment = dict(os.environ, CARGO_BUILD_JOBS='1', CMAKE_BUILD_PARALLEL_LEVEL='2',
        CARGO_HOME=str(ROOT / '.buildenv/ThirdParty/rust/cargo'))
    arguments = [cmake, '-S', str(source), '-B', str(build),
        f'-DCMAKE_MAKE_PROGRAM={ninja}',
        f'-DTDESKTOP_API_ID={api_id}', f'-DTDESKTOP_API_HASH={api_hash}',
        '-DDESKTOP_APP_ENABLE_LTO=OFF', '-DFETCHCONTENT_UPDATES_DISCONNECTED=ON',
        '-DSPARK_TDESKTOP_RUST_MANIFEST=' + str(ROOT / '.buildenv/Libraries/win64/tdesktop_rust/Cargo.toml')]
    with build_lock(build / '.spark-build.lock'):
        with log.open('wb') as output:
            result = subprocess.run(arguments, cwd=source, stdout=output, stderr=subprocess.STDOUT, env=environment)
    text = log.read_text(encoding='utf-8', errors='replace').replace(api_hash, '<redacted-api-hash>')
    log.write_text(text, encoding='utf-8')
    print(json.dumps({'configure_exit': result.returncode, 'hash_length': len(api_hash),
        'lto': 'OFF', 'build_started': False, 'log': str(log)}, indent=2))
    return result.returncode


if __name__ == '__main__':
    raise SystemExit(main())
