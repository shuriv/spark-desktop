from pathlib import Path
import json
import subprocess

import build_native_alpha_probe as probe


def main():
    output = probe.ROOT / '.buildenv/native-probe'
    cache = probe.cache_values(probe.BUILD / 'CMakeCache.txt')
    sources = ['spark/storage/spark_database.cpp', 'spark/ai/spark_hybrid_search.cpp', 'spark/ai/spark_llama_engine.cpp']
    results = []
    for relative in sources:
        obj = output / (relative.replace('/', '__') + '.obj')
        source = probe.SOURCES / relative
        command = probe.probe_command(probe.command_for(cache, relative), source, source, obj)
        log = output / (relative.replace('/', '__') + '-int8-fix.log')
        print('Compile diagnosed vector probe fix: ' + relative, flush=True)
        with log.open('wb') as stream:
            checked = subprocess.run(command, cwd=probe.BUILD, stdout=stream, stderr=subprocess.STDOUT)
        results.append({'source': relative, 'exit': checked.returncode, 'log': str(log)})
        if checked.returncode:
            return checked.returncode
    objects = [str(output / (relative.replace('/', '__') + '.obj')) for relative in probe.PROBE_SOURCES + ['__probe__']]
    if any(not Path(path).is_file() for path in objects):
        raise RuntimeError('A required previously compiled isolated probe object is missing.')
    exe = output / 'native-alpha-probe.exe'
    linker = Path(cache['CMAKE_CXX_COMPILER']).parent / 'link.exe'
    command = [str(linker), '/NOLOGO', '/INCREMENTAL:NO', '/OPT:REF', '/DEBUG:NONE', '/OUT:' + str(exe), *objects, *probe.native_libraries()]
    log = output / 'link-int8-fix.log'
    with log.open('wb') as stream:
        linked = subprocess.run(command, cwd=probe.BUILD, stdout=stream, stderr=subprocess.STDOUT)
    result = {'compile_results': results, 'link_exit': linked.returncode, 'probe': str(exe), 'application_objects_changed': False}
    (output / 'int8-fix-build-results.json').write_text(json.dumps(result, indent=2), encoding='utf-8')
    print(json.dumps(result, indent=2))
    return linked.returncode


if __name__ == '__main__':
    raise SystemExit(main())
