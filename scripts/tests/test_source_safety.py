from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import check_staged_safety as safety
import export_current_sources as snapshot


class SourceSafetyTests(unittest.TestCase):
    def test_actual_source_path_is_allowed(self):
        self.assertEqual(safety.check_path('source/Telegram/SourceFiles/spark/spark_runtime.cpp'), [])

    def test_private_build_account_data_is_rejected(self):
        for name in ('.buildenv/private/telegram_api.json', '.audit/session.v4.jsonl', 'source/tdata/settingss', 'docs/Spark.exe'):
            with self.subTest(name=name):
                self.assertTrue(safety.check_path(name))

    def test_path_traversal_is_rejected(self):
        self.assertTrue(safety.check_path('source/../private/token'))
        self.assertFalse(snapshot.safe_relative('../outside/file.cpp'))

    def test_tokens_and_literal_hashes_are_rejected(self):
        self.assertTrue(safety.check_content(b'ghp_' + b'x' * 40, []))
        self.assertTrue(safety.check_content(b'api_hash = "' + b'a' * 32 + b'"', []))

    def test_exact_private_credential_is_rejected_without_value(self):
        result = safety.check_content(b'prefix synthetic-private-value suffix', [b'synthetic-private-value'])
        self.assertEqual(result, ['matches local private developer credential'])
        self.assertNotIn('synthetic-private-value', str(result))

    def test_source_text_has_no_false_private_match(self):
        self.assertEqual(safety.check_content(b'const auto host = host(accountId);', []), [])

    def test_binary_and_oversize_content_is_rejected(self):
        self.assertTrue(safety.check_content(b'\0', []))
        self.assertTrue(safety.check_content(b'x' * (5 * 1024 * 1024 + 1), []))

    def test_snapshot_filters_runtime_and_secret_files(self):
        for name in ('spark/rs/target/release/a.lib', 'spark/private/key.json', 'spark/model.onnx', 'spark/__pycache__/a.pyc'):
            self.assertFalse(snapshot.safe_relative(name))
        self.assertTrue(snapshot.safe_relative('Telegram/SourceFiles/spark/rs/Cargo.lock'))


if __name__ == '__main__':
    unittest.main()
