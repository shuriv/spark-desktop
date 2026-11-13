from pathlib import Path
import contextlib
import io
import json
import struct
import sys
import tempfile
from types import SimpleNamespace
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import spark_build_guard as guard


def header():
    return b'# ninjadeps\n' + struct.pack('<I', 4)


def path_record(name, index):
    raw = name.encode('utf-8')
    raw += b'\0' * ((-len(raw)) % 4)
    payload = raw + struct.pack('<I', (~index) & 0xffffffff)
    return struct.pack('<I', len(payload)) + payload


def deps_record(node, refs):
    payload = struct.pack('<IQ', node, 123) + b''.join(struct.pack('<I', value) for value in refs)
    return struct.pack('<I', len(payload) | 0x80000000) + payload


class DependencyLogTests(unittest.TestCase):
    def test_valid_empty_header(self):
        self.assertEqual(guard.inspect_deps(header())['status'], 'VALID')

    def test_valid_path_and_dependency_records(self):
        raw = header() + path_record('object.obj', 0) + path_record('header.h', 1) + deps_record(0, [1])
        result = guard.inspect_deps(raw)
        self.assertEqual(result['status'], 'VALID')
        self.assertEqual(result['paths'], 2)
        self.assertEqual(result['records'], 1)

    def test_concurrent_writer_checksum_fault_identifies_record_start(self):
        valid = header() + path_record('first.obj', 0)
        raw = valid + path_record('second.obj', 10)
        result = guard.inspect_deps(raw)
        self.assertEqual(result['status'], 'CORRUPT')
        self.assertEqual(result['fault']['offset'], len(valid))
        self.assertIn('checksum', result['fault']['reason'])
        self.assertEqual(guard.inspect_deps(raw[:result['fault']['offset']])['status'], 'VALID')

    def test_partial_record_is_rejected(self):
        raw = header() + path_record('object.obj', 0)
        self.assertEqual(guard.inspect_deps(raw[:-2])['status'], 'CORRUPT')
        self.assertEqual(guard.inspect_deps(header() + b'\x01')['status'], 'CORRUPT')

    def test_bad_header_or_version_is_rejected(self):
        self.assertEqual(guard.inspect_deps(b'not a log')['status'], 'CORRUPT')
        self.assertEqual(guard.inspect_deps(b'# ninjadeps\n' + struct.pack('<I', 3))['status'], 'CORRUPT')

    def test_unknown_dependency_is_rejected(self):
        raw = header() + path_record('object.obj', 0) + deps_record(0, [1])
        self.assertEqual(guard.inspect_deps(raw)['status'], 'CORRUPT')


class ApiTests(unittest.TestCase):
    def test_valid_format_is_accepted_without_contacting_telegram(self):
        self.assertEqual(guard.api_problems('9999999', 'aB' * 16), [])

    def test_malformed_hash_does_not_leak_its_value(self):
        secret = 'abcdef1234567890' * 2 + '24'
        problems = guard.api_problems('9999999', secret)
        self.assertTrue(problems)
        self.assertIn('length=34', problems[0])
        self.assertNotIn(secret, str(problems))

    def test_test_only_id_is_blocked(self):
        self.assertIn('TEST ONLY', guard.api_problems('17349', 'a' * 32)[0])

    def test_invalid_ids_and_non_hex_hashes_are_rejected(self):
        for value in ('0', '-1', 'hello', str(1 << 31)):
            self.assertTrue(guard.api_problems(value, 'a' * 32))
        self.assertTrue(guard.api_problems('9999999', 'z' * 32))


class BuildGuardTests(unittest.TestCase):
    def fixture(self, root, api_hash='a' * 32, force=False):
        build = root / 'build'
        build.mkdir()
        (build / 'CMakeCache.txt').write_text(
            'TDESKTOP_API_ID:STRING=9999999\n'
            f'TDESKTOP_API_HASH:STRING={api_hash}\n'
            'DESKTOP_APP_ENABLE_LTO:INTERNAL=OFF\n'
            'CMAKE_COMMAND:FILEPATH=cmake\n'
            'CMAKE_MAKE_PROGRAM:FILEPATH=ninja\n', encoding='utf-8')
        (build / 'build.ninja').write_text('LINK_FLAGS = ' + ('/FORCE:MULTIPLE' if force else '/INCREMENTAL:NO') + '\n', encoding='utf-8')
        (build / '.ninja_deps').write_bytes(header())
        return build

    def test_cache_values_ignore_comments(self):
        cache = guard.read_cache('// ignored:STRING=secret\nX:BOOL=OFF\n# other\n')
        self.assertEqual(cache, {'X': 'OFF'})

    def test_force_is_a_release_blocker(self):
        with tempfile.TemporaryDirectory() as temp:
            build = self.fixture(Path(temp).resolve(), force=True)
            report = guard.inspect_build(build)
            self.assertTrue(report['force_link'])
            self.assertTrue(any('/FORCE' in p for p in report['blockers']))
            self.assertNotIn('a' * 32, json.dumps(report))

    def test_default_mode_starts_no_subprocess(self):
        with tempfile.TemporaryDirectory() as temp:
            build = self.fixture(Path(temp).resolve())
            with mock.patch.object(guard.subprocess, 'run') as run, contextlib.redirect_stdout(io.StringIO()):
                self.assertEqual(guard.main(['--build-dir', str(build)]), 0)
                run.assert_not_called()

    def test_build_with_blockers_starts_no_subprocess(self):
        with tempfile.TemporaryDirectory() as temp:
            build = self.fixture(Path(temp).resolve(), api_hash='a' * 34)
            with mock.patch.object(guard, 'DEFAULT_BUILD', build), mock.patch.object(guard.subprocess, 'run') as run, contextlib.redirect_stdout(io.StringIO()):
                self.assertEqual(guard.main(['--build-dir', str(build), '--build']), 2)
                run.assert_not_called()

    def test_single_writer_lock_releases_on_exception(self):
        with tempfile.TemporaryDirectory() as temp:
            lock = Path(temp).resolve() / 'build.lock'
            with self.assertRaises(ValueError):
                with guard.build_lock(lock):
                    with self.assertRaises(OSError):
                        with guard.build_lock(lock):
                            self.fail('second writer acquired the lock')
                    raise ValueError('test')
            with guard.build_lock(lock):
                pass

    def test_object_count_and_fail_fast_command(self):
        text = '[1/4] Building CXX object one.obj\n[2/4] Building C object two.obj\n[3/4] Linking CXX executable Telegram.exe\n'
        self.assertEqual(guard.count_objects(text), 2)
        command = guard.one_build_command('cmake', Path('build'), 2)
        self.assertIn('Telegram', command)
        self.assertEqual(command[-3:], ['--', '-k', '1'])
        self.assertNotIn('--clean-first', command)

    def run_fake_build(self, root, build, fake_run, extra=()):
        with mock.patch.object(guard, 'ROOT', root), mock.patch.object(guard, 'DEFAULT_BUILD', build), mock.patch.object(guard, 'other_ninja_processes', return_value=False), mock.patch.object(guard.subprocess, 'run', side_effect=fake_run) as run, contextlib.redirect_stdout(io.StringIO()):
            result = guard.main(['--build-dir', str(build), '--build', *extra])
        return result, run

    def test_large_plan_does_not_start_a_real_build(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp).resolve()
            build = self.fixture(root)
            def fake_run(command, **kwargs):
                self.assertIn('-n', command)
                kwargs['stdout'].write((''.join(f'[{i}/101] Building CXX object {i}.obj\n' for i in range(101))).encode())
                return SimpleNamespace(returncode=0)
            result, run = self.run_fake_build(root, build, fake_run)
            self.assertEqual(result, 2)
            self.assertEqual(run.call_count, 1)

    def test_failed_dry_run_does_not_start_a_build(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp).resolve()
            build = self.fixture(root)
            result, run = self.run_fake_build(root, build, lambda *a, **k: SimpleNamespace(returncode=1))
            self.assertEqual(result, 1)
            self.assertEqual(run.call_count, 1)

    def test_failed_build_is_not_retried_or_packaged(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp).resolve()
            build = self.fixture(root)
            calls = []
            def fake_run(command, **kwargs):
                calls.append(command)
                if '--build' in command:
                    self.assertEqual(kwargs['env']['CARGO_BUILD_JOBS'], '1')
                    self.assertEqual(kwargs['env']['CMAKE_BUILD_PARALLEL_LEVEL'], '2')
                return SimpleNamespace(returncode=0 if '-n' in command else 7)
            result, run = self.run_fake_build(root, build, fake_run)
            self.assertEqual(result, 7)
            self.assertEqual(run.call_count, 2)
            self.assertIn('-n', calls[0])
            self.assertIn('--build', calls[1])
            self.assertEqual(calls[1][-3:], ['--', '-k', '1'])


if __name__ == '__main__':
    unittest.main()
