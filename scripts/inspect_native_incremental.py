from __future__ import annotations

import argparse
from datetime import datetime, timezone
import json
from pathlib import Path
import subprocess
import tempfile

import spark_build_guard as guard


def plan(report, build, target, log):
    with tempfile.TemporaryDirectory(prefix='spark_readonly_plan_') as directory:
        manifest = Path(directory) / 'probe.ninja'
        manifest.write_bytes((build / 'build.ninja').read_bytes())
        with log.open('wb') as stream:
            result = subprocess.run([report['ninja'], '-C', str(build), '-f', str(manifest),
                '-n', '-d', 'explain', target], stdout=stream, stderr=subprocess.STDOUT, timeout=60)
    text = log.read_text(encoding='utf-8', errors='replace')
    return result.returncode, guard.count_objects(text), text


def main(argv=None):
    parser = argparse.ArgumentParser(description='Inspect native incremental plan; --settle-lang executes only reviewed compiler-free language codegen.')
    parser.add_argument('--settle-lang', action='store_true')
    args = parser.parse_args(argv)
    build = guard.DEFAULT_BUILD.resolve()
    report = guard.inspect_build(build)
    stamp = datetime.now(timezone.utc).strftime('%Y%m%dT%H%M%S%fZ')
    logs = guard.ROOT / '.buildenv/native-build'
    logs.mkdir(parents=True, exist_ok=True)
    if report['blockers']:
        print(json.dumps(report, indent=2))
        return 2
    with guard.build_lock(build / '.spark-build.lock'):
        if guard.other_ninja_processes():
            print('Another Ninja writer exists; inspection refused.')
            return 2
        if args.settle_lang:
            target = 'Telegram/gen/lang_subsets.timestamp'
            log = logs / f'lang-settle-{stamp}.log'
            code, objects, text = plan(report, build, target, log)
            if code or objects or 'cargo rustc' in text.lower() or 'linking' in text.lower():
                print('Language target was not compiler-free; nothing executed.')
                return 2
            with log.open('ab') as stream:
                generated = subprocess.run([report['ninja'], '-C', str(build), '-j', '1', '-k', '1', target],
                    stdout=stream, stderr=subprocess.STDOUT, timeout=120)
            if generated.returncode:
                print(f'Language codegen failed; inspect {log}. No retry.')
                return generated.returncode
        log = logs / f'incremental-review-{stamp}.log'
        code, objects, text = plan(report, build, 'Telegram', log)
    result = {'plan_exit': code, 'planned_objects': objects,
        'relink_planned': 'Linking CXX executable Telegram.exe' in text,
        'deps_status': report['dependency_log']['status'], 'force_link': report['force_link'],
        'lto': report['lto'], 'plan_log': str(log), 'compiler_started': False}
    (logs / 'incremental-review-latest.json').write_text(json.dumps(result, indent=2), encoding='utf-8')
    print(json.dumps(result, indent=2))
    return code


if __name__ == '__main__':
    raise SystemExit(main())
