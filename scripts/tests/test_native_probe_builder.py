from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import build_native_alpha_probe as probe


class NativeProbeTemplateTests(unittest.TestCase):
    def test_default_probe_mode_starts_no_subprocess(self):
        from unittest import mock
        with mock.patch.object(probe.subprocess, 'run') as run:
            self.assertEqual(probe.main([]), 0)
            run.assert_not_called()

    def test_isolated_command_removes_pch_and_private_api_definitions(self):
        old = Path(r'C:\checkout\spark\ai.cpp')
        new = Path(r'C:\probe\test.cpp')
        output = Path(r'C:\probe\test.obj')
        command = ('cl.exe /Fo"old.obj" /Fd"old.pdb" /Fp"old.pch" /Yu"stdafx.h" /FI"stdafx.h" /showIncludes '
            '-DSPARK_DESKTOP_BUILD=1 -DSPARK_ENABLE_ONNX=1 -DSPARK_ENABLE_WHISPER=1 '
            '-DTDESKTOP_API_ID=123 -DTDESKTOP_API_HASH=synthetic-private '
            '-DLANG_KEYS_SUBSET=generated -c ' + old.as_posix())
        result = probe.probe_command(command, old, new, output)
        self.assertNotIn('/Yu', result)
        self.assertNotIn('/Fp', result)
        self.assertNotIn('/FI"stdafx.h"', result)
        self.assertIn('basic_types.h', result)
        self.assertNotIn('TDESKTOP_API_', result)
        self.assertNotIn('SPARK_DESKTOP_BUILD', result)
        self.assertNotIn('old.obj', result)
        self.assertIn('SPARK_ENABLE_ONNX=1', result)
        self.assertIn('SPARK_ENABLE_WHISPER=1', result)
        self.assertIn(new.as_posix(), result)
        self.assertIn(str(output), result)

    def test_application_sources_are_read_only_probe_inputs(self):
        self.assertIn('spark/ai/spark_ai_engine.cpp', probe.PROBE_SOURCES)
        self.assertIn('spark/storage/spark_database.cpp', probe.PROBE_SOURCES)
        self.assertIn('spark/plugins/spark_plugin_engine.cpp', probe.PROBE_SOURCES)
        self.assertNotIn('main.cpp', probe.PROBE_SOURCES)


if __name__ == '__main__':
    unittest.main()
