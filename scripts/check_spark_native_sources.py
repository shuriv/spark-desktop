from __future__ import annotations

import argparse
import json
from pathlib import Path
import re
import subprocess
import sys


def read_cache(path: Path) -> dict[str, str]:
    result = {}
    for line in path.read_text(encoding='utf-8').splitlines():
        if '=' in line and ':' in line.split('=', 1)[0] and not line.startswith(('#', '//')):
            key, value = line.split('=', 1)
            result[key.split(':', 1)[0]] = value
    return result


def remove_option(command: str, pattern: str) -> str:
    return re.sub(pattern, ' ', command, flags=re.I)


def debug_syntax_command(command: str) -> str:
    argument = r'(?:"[^"]*"|[^\s]+)'
    for flag in ('Fo', 'Fd', 'Fp', 'Yu', 'Yc'):
        command = remove_option(command, rf'\s[-/]{flag}{argument}')
    command = remove_option(command, r'\s/showIncludes\b')
    command = remove_option(command, r'\s[-/]MP\d*\b')
    command = remove_option(command, r'\s[-/]D(?:NDEBUG|QT_NO_DEBUG)\b')
    command = remove_option(command, r'\s[-/](?:O2|Ob2)\b')
    command = re.sub(r'\s[-/]MT\b', ' /MTd', command, flags=re.I)
    command = re.sub(r'\s-c\s', ' /D_DEBUG /Zs ', command)
    if '/Zs' not in command:
        raise ValueError('could not isolate a syntax-only compilation')
    return command


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description='Check selected native C++ sources with Debug preprocessing; no Ninja build, link, PCH or object output.')
    parser.add_argument('--build-dir', type=Path, required=True)
    parser.add_argument('--output-dir', type=Path, required=True)
    parser.add_argument('--sources', nargs='+', required=True)
    parser.add_argument('--define', action='append', default=[])
    args = parser.parse_args(argv)
    build = args.build_dir.resolve()
    output = args.output_dir.resolve()
    output.mkdir(parents=True, exist_ok=True)
    cache = read_cache(build / 'CMakeCache.txt')
    ninja = cache['CMAKE_MAKE_PROGRAM']
    compiler = cache['CMAKE_CXX_COMPILER'].replace('\\', '/').lower()
    results = []
    for relative in args.sources:
        relative = relative.replace('\\', '/')
        target = f'Telegram/CMakeFiles/Telegram.dir/SourceFiles/{relative}.obj'
        template = relative
        graph = (build / 'build.ninja').read_text(encoding='utf-8').replace('\\', '/')
        if target not in graph:
            template = 'spark/spark_host.cpp'
            target = f'Telegram/CMakeFiles/Telegram.dir/SourceFiles/{template}.obj'
        commands = output / (relative.replace('/', '__') + '.commands')
        with commands.open('wb') as stream:
            query = subprocess.run([ninja, '-C', str(build), '-t', 'commands', target], stdout=stream, stderr=subprocess.STDOUT)
        if query.returncode:
            print(f'Command query failed for {relative}: exit {query.returncode}')
            return query.returncode
        lines = commands.read_text(encoding='utf-8', errors='replace').splitlines()
        hidden_hash = cache.get('TDESKTOP_API_HASH', '')
        if hidden_hash:
            commands.write_text('\n'.join(lines).replace(hidden_hash, '<redacted-api-hash>'), encoding='utf-8')
        selected = [line for line in lines if compiler in line.replace('\\', '/').lower() and template.lower() in line.replace('\\', '/').lower()]
        if not selected:
            print(f'Native command not found for {relative}')
            return 2
        selected_command = selected[-1]
        if template != relative:
            source_root = Path(cache['CMAKE_HOME_DIRECTORY']) / 'Telegram/SourceFiles'
            selected_command = selected_command.replace(str(source_root / template).replace('/', '\\'), str(source_root / relative).replace('/', '\\'))
            selected_command = selected_command.replace((source_root / template).as_posix(), (source_root / relative).as_posix())
        command = debug_syntax_command(selected_command)
        if args.define:
            command += ' ' + ' '.join('/D' + value for value in args.define)
        log = output / (relative.replace('/', '__') + '.log')
        print(f'Debug syntax check: {relative}', flush=True)
        with log.open('wb') as stream:
            checked = subprocess.run(command, cwd=build, stdout=stream, stderr=subprocess.STDOUT)
        text = log.read_text(encoding='utf-8', errors='replace')
        text = re.sub(r'(?i)(TDESKTOP_API_HASH[= ]+)[0-9a-f]+', r'\1<redacted>', text)
        log.write_text(text, encoding='utf-8')
        results.append({'source': relative, 'exit': checked.returncode, 'log': str(log)})
        (output / 'results.json').write_text(json.dumps(results, indent=2), encoding='utf-8')
        if checked.returncode:
            print(f'FAILED: {relative}; exit={checked.returncode}; log={log}')
            return checked.returncode
    print(f'Debug syntax checks passed: {len(results)}. No objects, links or native build were run.')
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
