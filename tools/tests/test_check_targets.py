"""Script integration tests must not force unrelated whole-tree builds."""
import argparse
import contextlib
import io
from pathlib import Path
import sys
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import check


class ScriptBuildTargets(unittest.TestCase):
    def run_plan(self, infos):
        args = argparse.Namespace(preset='linux-asan', test=','.join(infos), filter=None)
        with patch.object(check, 'ensure_configured', return_value=True), \
                patch.object(check, 'find_test', side_effect=lambda _, n: infos[n]), \
                patch.object(check, 'build', return_value=True) as build, \
                patch.object(check, 'run_one_test', return_value=0), \
                contextlib.redirect_stdout(io.StringIO()):
            result = check.cmd_test(args)
        return result, build

    def test_script_builds_declared_app_without_whole_tree(self):
        result, build = self.run_plan({'cli': (
            ['/usr/bin/python3', 'cli_test.py', 'app'],
            {'LABELS': ['build-target:smartvektor_wav']})})
        self.assertEqual(result, 0)
        build.assert_called_once_with('linux-asan', ['smartvektor_wav'])

    def test_mixed_binary_and_script_preserve_all_prerequisites(self):
        exe = str(Path(check.ROOT) / 'build/linux-asan/wav_test')
        result, build = self.run_plan({'unit': ([exe], {}), 'cli': (
            ['/usr/bin/python3', 'cli_test.py'],
            {'LABELS': ['build-target:smartvektor_wav', 'build-target:helper']})})
        self.assertEqual(result, 0)
        build.assert_called_once_with('linux-asan', ['helper', 'smartvektor_wav', 'wav_test'])

    def test_legacy_script_still_builds_whole_tree(self):
        result, build = self.run_plan({'qemu': (['qemu_run.py', '--image', 'app.img'], {})})
        self.assertEqual(result, 0)
        build.assert_called_once_with('linux-asan', [])

    def test_invalid_label_refuses_before_build(self):
        result, build = self.run_plan({'cli': (['python3', 'test.py'], {'LABELS': ['build-target:']})})
        self.assertEqual(result, 1)
        build.assert_not_called()

    def test_sibling_build_directory_is_not_a_native_target(self):
        directory = str(Path(check.ROOT) / 'build/linux-asan')
        self.assertIsNone(check.test_build_targets([directory + '-other/foreign'], {}, directory))

    def test_negative_control_detects_old_whole_tree_fallback(self):
        with patch.object(check, 'test_build_targets', return_value=None):
            with self.assertRaises(AssertionError):
                self.test_script_builds_declared_app_without_whole_tree()


if __name__ == '__main__':
    unittest.main()
