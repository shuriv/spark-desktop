from pathlib import Path
import json
import sys
import tempfile
from types import SimpleNamespace
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import verify_candidate_runtime as runtime


class CandidateRuntimeTests(unittest.TestCase):
    def fixture(self, root):
        for relative in runtime.REQUIRED:
            path = root / relative
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(b'synthetic-runtime-fixture')
        manifest = {'sha256': runtime.digest(root / 'Spark.exe'), 'runtime_files': []}
        for relative in runtime.REQUIRED:
            path = root / relative
            manifest['runtime_files'].append({'path': relative, 'bytes': path.stat().st_size,
                'sha256': runtime.digest(path)})
        (root / 'candidate-manifest.json').write_text(json.dumps(manifest), encoding='utf-8')
        (root / 'spark_runtime/models/models-verified.json').write_text('[]', encoding='utf-8')
        return manifest

    def test_missing_runtime_starts_no_python(self):
        with tempfile.TemporaryDirectory() as temp, mock.patch.object(runtime.subprocess, 'run') as run:
            with self.assertRaises(ValueError):
                runtime.validate(Path(temp))
            run.assert_not_called()

    def test_changed_executable_is_rejected(self):
        with tempfile.TemporaryDirectory() as temp, mock.patch.object(runtime.subprocess, 'run') as run:
            root = Path(temp).resolve()
            self.fixture(root)
            (root / 'Spark.exe').write_bytes(b'changed-fixture')
            with self.assertRaises(ValueError):
                runtime.validate(root)
            run.assert_not_called()

    def test_manifest_traversal_is_rejected_before_read(self):
        with tempfile.TemporaryDirectory() as temp, mock.patch.object(runtime.subprocess, 'run') as run:
            root = Path(temp).resolve()
            manifest = self.fixture(root)
            manifest['runtime_files'].append({'path': '../outside.key', 'bytes': 0, 'sha256': 'unknown'})
            (root / 'candidate-manifest.json').write_text(json.dumps(manifest), encoding='utf-8')
            with self.assertRaises(ValueError):
                runtime.validate(root)
            run.assert_not_called()

    def test_python_import_failure_is_not_accepted(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp).resolve()
            self.fixture(root)
            with mock.patch.object(runtime.subprocess, 'run', return_value=SimpleNamespace(returncode=1)):
                with self.assertRaises(ValueError):
                    runtime.validate(root)

    def test_fixture_success_requires_observed_import_marker(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp).resolve()
            self.fixture(root)
            def imports(command, **kwargs):
                self.assertIn('-I', command)
                self.assertIn('-S', command)
                kwargs['stdout'].write(b'PORTABLE_PYTHON_IMPORTS_PASS\n')
                return SimpleNamespace(returncode=0)
            with mock.patch.object(runtime.subprocess, 'run', side_effect=imports):
                self.assertEqual(runtime.validate(root)['status'], 'PASS')


if __name__ == '__main__':
    unittest.main()
