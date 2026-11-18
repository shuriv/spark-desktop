from __future__ import annotations

import argparse
import json
from pathlib import Path
import tomllib


def write_if_changed(path: Path, content: str) -> bool:
    data = content.encode('utf-8')
    if path.is_file() and path.read_bytes() == data:
        return False
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(data)
    return True


def compose(spark_manifest: Path, upstream_manifest: Path, output: Path, sqlcipher: bool = False) -> dict:
    spark_manifest = spark_manifest.resolve()
    upstream_manifest = upstream_manifest.resolve()
    output = output.resolve()
    for manifest, package in ((spark_manifest, 'spark_rs'), (upstream_manifest, 'tdesktop_rust')):
        values = tomllib.loads(manifest.read_text(encoding='utf-8'))
        if values.get('package', {}).get('name') != package:
            raise ValueError(f'unexpected package in {manifest}; required {package}')
        if not (manifest.parent / 'src/lib.rs').is_file():
            raise ValueError(f'library source missing for {package}')
    spark_path = json.dumps(spark_manifest.parent.as_posix())
    upstream_path = json.dumps(upstream_manifest.parent.as_posix())
    features = ['hf-tokenizer'] + (['sqlcipher'] if sqlcipher else [])
    sqlite_feature = ', features = ' + json.dumps(features)
    manifest_text = (
        '[package]\n'
        'name = "spark_native_runtime"\n'
        'version = "0.1.0"\n'
        'edition = "2024"\n'
        'publish = false\n\n'
        '[workspace]\n\n'
        '[lib]\n'
        'crate-type = ["staticlib"]\n\n'
        '[dependencies]\n'
        f'spark_rs = {{ path = {spark_path}, default-features = false{sqlite_feature} }}\n'
        f'tdesktop_rust = {{ path = {upstream_path} }}\n\n'
        '[profile.release]\n'
        'lto = false\n'
        'codegen-units = 16\n'
        'debug = false\n'
        'panic = "unwind"\n\n'
        '[profile.dev]\n'
        'debug = 1\n'
        'opt-level = 0\n'
        'panic = "unwind"\n'
    )
    source = (
        'pub use spark_rs;\n'
        'pub use tdesktop_rust;\n\n'
        '#[unsafe(no_mangle)]\n'
        'pub extern "C" fn spark_native_runtime_version() -> u32 {\n'
        '    1\n'
        '}\n'
    )
    changed = [str(path) for path, data in ((output / 'Cargo.toml', manifest_text), (output / 'src/lib.rs', source)) if write_if_changed(path, data)]
    return {'manifest': str(output / 'Cargo.toml'), 'changed_files': changed, 'composition': ['spark_rs', 'tdesktop_rust'], 'single_static_runtime': True}


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description='Generate one Rust staticlib crate for Spark and upstream wallet/tlottie; never modify upstream sources.')
    parser.add_argument('--spark-manifest', type=Path, required=True)
    parser.add_argument('--upstream-manifest', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--sqlcipher', action='store_true')
    args = parser.parse_args(argv)
    try:
        result = compose(args.spark_manifest, args.upstream_manifest, args.output, args.sqlcipher)
    except (OSError, ValueError, tomllib.TOMLDecodeError) as error:
        print(f'Native runtime composition failed: {error}')
        return 1
    print(json.dumps(result, indent=2))
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
