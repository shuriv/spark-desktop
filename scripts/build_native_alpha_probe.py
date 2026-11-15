from __future__ import annotations

import argparse
import json
from pathlib import Path
import re
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parent.parent
BUILD = ROOT / '.buildenv/tdesktop/out/SparkWin64'
SOURCES = ROOT / '.buildenv/tdesktop/Telegram/SourceFiles'
PROBE_SOURCES = [
    'spark/spark_settings.cpp', 'spark/spark_host.cpp',
    'spark/storage/spark_database.cpp', 'spark/storage/spark_archive_crypto.cpp',
    'spark/ai/spark_llama_engine.cpp', 'spark/ai/spark_whisper_engine.cpp',
    'spark/ai/spark_embedding_engine.cpp', 'spark/ai/spark_hybrid_search.cpp',
    'spark/ai/spark_ai_engine.cpp', 'spark/plugins/schema_bridge.cpp',
    'spark/plugins/spark_python_modules.cpp', 'spark/plugins/spark_plugin_engine.cpp',
]


def cache_values(path):
    values = {}
    for line in path.read_text(encoding='utf-8').splitlines():
        if '=' in line and ':' in line.split('=', 1)[0] and not line.startswith(('#', '//')):
            key, value = line.split('=', 1)
            values[key.split(':', 1)[0]] = value
    return values


def query_commands(ninja, target):
    with tempfile.TemporaryFile() as stream:
        result = subprocess.run([ninja, '-C', str(BUILD), '-t', 'commands', target], stdout=stream, stderr=subprocess.STDOUT)
        if result.returncode:
            raise RuntimeError(f'Native command query failed (exit {result.returncode}).')
        stream.seek(0)
        return stream.read().decode('utf-8', errors='replace').splitlines()


def command_for(cache, relative):
    target = 'Telegram/CMakeFiles/Telegram.dir/SourceFiles/' + relative + '.obj'
    compiler = cache['CMAKE_CXX_COMPILER'].replace('\\', '/').lower()
    lines = query_commands(cache['CMAKE_MAKE_PROGRAM'], target)
    found = [line for line in lines if compiler in line.replace('\\', '/').lower()
        and relative.lower() in line.replace('\\', '/').lower()]
    if not found:
        raise RuntimeError(f'Native compiler template missing: {relative}')
    return found[-1]


def probe_command(command, old_source, source, output):
    argument = r'(?:"[^"]*"|[^\s]+)'
    for flag in ('Fo', 'Fd', 'Fp', 'Yu', 'Yc', 'FI'):
        command = re.sub(rf'\s[-/]{flag}{argument}', ' ', command, flags=re.I)
    command = re.sub(r'\s/showIncludes\b|\s[-/]MP\d*\b', ' ', command, flags=re.I)
    command = re.sub(r'\s[-/]DSPARK_DESKTOP_BUILD(?:=\S+)?', ' ', command)
    command = re.sub(r'\s[-/]DTDESKTOP_API_(?:ID|HASH)(?:=\S+)?', ' ', command)
    command = re.sub(r'\s[-/]DLANG_KEYS_SUBSET(?:=\S+)?', ' ', command)
    command = command.replace(old_source.as_posix(), source.as_posix())
    command = command.replace(str(old_source).replace('/', '\\'), str(source).replace('/', '\\'))
    return command + ' /FI"' + str(SOURCES.parent / 'lib_base/base/basic_types.h') + '" /Fo"' + str(output) + '"'


def native_libraries():
    text = (BUILD / 'build.ninja').read_text(encoding='utf-8')
    lists = [line.split('=', 1)[1].strip() for line in text.splitlines() if line.strip().startswith('LINK_LIBRARIES =')]
    if not lists:
        raise RuntimeError('Native linker library list is missing.')
    value = max(lists, key=len).replace('$ ', ' ')
    result = []
    for token in shlex.split(value, posix=False):
        token = token.strip('"')
        if not token.lower().endswith(('.lib', '.a')):
            continue
        path = Path(token)
        if path.is_absolute():
            result.append(str(path))
        elif '/' in token or '\\' in token:
            result.append(str((BUILD / path).resolve()))
        else:
            result.append(token)
    if not any('spark_native_runtime' in value for value in result):
        raise RuntimeError('Composed Rust/SQLCipher archive is not in the native library list.')
    return result


def main(argv=None):
    parser = argparse.ArgumentParser(description='Build an isolated real-backend probe only after the native coordinator campaign finishes; never alter application build objects.')
    parser.add_argument('--output', type=Path, default=ROOT / '.buildenv/native-probe')
    parser.add_argument('--build', action='store_true')
    args = parser.parse_args(argv)
    if not args.build:
        print(json.dumps({'mode': 'inspection-only', 'probe_sources': len(PROBE_SOURCES) + 1,
            'compiler_started': False, 'build_requires': '--build after the native campaign is collected'}, indent=2))
        return 0
    import spark_build_guard as guard
    if guard.other_ninja_processes():
        print('Another Ninja writer exists; probe compilation refused. No process stopped.')
        return 2
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=True)
    cache = cache_values(BUILD / 'CMakeCache.txt')
    probe = ROOT / 'scripts/tests/native_alpha_probe.cpp'
    if not probe.is_file():
        raise RuntimeError('Probe source is missing.')
    objects = []
    results = []
    for relative in PROBE_SOURCES + ['__probe__']:
        template = 'spark/ai/spark_ai_engine.cpp' if relative == '__probe__' else relative
        source = probe if relative == '__probe__' else SOURCES / relative
        obj = output / (relative.replace('/', '__') + '.obj')
        command = probe_command(command_for(cache, template), SOURCES / template, source, obj)
        log = output / (relative.replace('/', '__') + '.log')
        print(f'Compile isolated backend probe: {relative}', flush=True)
        with log.open('wb') as stream:
            result = subprocess.run(command, cwd=BUILD, stdout=stream, stderr=subprocess.STDOUT)
        results.append({'source': relative, 'exit': result.returncode, 'log': str(log)})
        if result.returncode:
            print(f'Probe compilation failed; inspect {log}. No retry/link was started.')
            return result.returncode
        objects.append(str(obj))
    libraries = native_libraries()
    exe = output / 'native-alpha-probe.exe'
    compiler_dir = Path(cache['CMAKE_CXX_COMPILER']).parent
    linker = compiler_dir / 'link.exe'
    command = [str(linker), '/NOLOGO', '/INCREMENTAL:NO', '/OPT:REF', '/DEBUG:NONE', '/OUT:' + str(exe), *objects, *libraries]
    log = output / 'link.log'
    with log.open('wb') as stream:
        linked = subprocess.run(command, cwd=BUILD, stdout=stream, stderr=subprocess.STDOUT)
    result = {'compile_results': results, 'link_exit': linked.returncode, 'probe': str(exe),
        'normal_archive_linkage': True, 'application_objects_modified': False, 'real_account_used': False}
    (output / 'build-results.json').write_text(json.dumps(result, indent=2), encoding='utf-8')
    print(json.dumps({'compile_sources': len(results), 'link_exit': linked.returncode, 'probe': str(exe), 'log': str(log)}, indent=2))
    return linked.returncode


if __name__ == '__main__':
    raise SystemExit(main())
