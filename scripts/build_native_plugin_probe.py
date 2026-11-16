from pathlib import Path
import json
import subprocess

import build_native_alpha_probe as probe
import spark_build_guard as guard


def main():
    if guard.other_ninja_processes():
        raise RuntimeError('Another native writer is active; plugin probe build refused.')
    output = probe.ROOT / '.buildenv/native-probe'
    cache = probe.cache_values(probe.BUILD / 'CMakeCache.txt')
    source = probe.SOURCES / 'spark/plugins/spark_plugin_engine.cpp'
    obj = output / 'spark__plugins__spark_plugin_engine.cpp.obj'
    command = probe.probe_command(probe.command_for(cache, 'spark/plugins/spark_plugin_engine.cpp'), source, source, obj)
    with (output / 'plugin-engine-lifecycle-fix-compile.log').open('wb') as stream:
        checked = subprocess.run(command, cwd=probe.BUILD, stdout=stream, stderr=subprocess.STDOUT)
    if checked.returncode:
        return checked.returncode
    for relative in ('spark/plugins/spark_python_modules.cpp',):
        module_source = probe.SOURCES / relative
        module_object = output / (relative.replace('/', '__') + '.obj')
        command = probe.probe_command(probe.command_for(cache, relative), module_source, module_source, module_object)
        with (output / 'plugin-native-modules-compile.log').open('wb') as stream:
            checked = subprocess.run(command, cwd=probe.BUILD, stdout=stream, stderr=subprocess.STDOUT)
        if checked.returncode:
            return checked.returncode
    source = probe.ROOT / 'scripts/tests/native_plugin_probe.cpp'
    template = 'spark/ai/spark_ai_engine.cpp'
    obj = output / 'native_plugin_probe.obj'
    command = probe.probe_command(probe.command_for(cache, template), probe.SOURCES / template, source, obj)
    with (output / 'native-plugin-probe-compile.log').open('wb') as stream:
        checked = subprocess.run(command, cwd=probe.BUILD, stdout=stream, stderr=subprocess.STDOUT)
    if checked.returncode:
        print('Native plugin fixture compilation failed; no link/retry.')
        return checked.returncode
    objects = [str(output / (relative.replace('/', '__') + '.obj')) for relative in probe.PROBE_SOURCES]
    if any(not Path(path).is_file() for path in objects):
        raise RuntimeError('Previously validated backend object is missing; no automatic full rebuild.')
    exe = output / 'native-plugin-probe.exe'
    linker = Path(cache['CMAKE_CXX_COMPILER']).parent / 'link.exe'
    command = [str(linker), '/NOLOGO', '/INCREMENTAL:NO', '/OPT:REF', '/DEBUG:NONE', '/OUT:' + str(exe), *objects, str(obj), *probe.native_libraries()]
    with (output / 'native-plugin-probe-link.log').open('wb') as stream:
        linked = subprocess.run(command, cwd=probe.BUILD, stdout=stream, stderr=subprocess.STDOUT)
    result = {'probe_compile_exit': checked.returncode, 'link_exit': linked.returncode,
        'probe': str(exe), 'application_objects_modified': False}
    (output / 'plugin-probe-build-results.json').write_text(json.dumps(result, indent=2), encoding='utf-8')
    print(json.dumps(result, indent=2))
    return linked.returncode


if __name__ == '__main__':
    raise SystemExit(main())
