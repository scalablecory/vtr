"""Every QEMU run uses the pinned build (decision 0049; the owner, 2026-12-13): a test or
tool names qemu-system-* only through qemu_run.qemu_binary, never as a bare command, which
would run Ubuntu's older QEMU from PATH."""
from pathlib import Path
import os
import re
import subprocess
import sys
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools' / 'test-runner'))
import qemu_run  # noqa: E402

# A string literal that is a qemu-system-* command, not the argument of qemu_binary().
BARE = re.compile(r"""(?<!qemu_binary\()(['"])qemu-system-[a-z0-9_]+\1""")
# Files that name the binaries for another reason: the build script installs them, the CI
# setup installs the distribution's package for the GitHub runner.
EXEMPT = {'tools/qemu/build-qemu.sh', 'tools/ci/setup-github.sh'}


def tracked_sources():
    out = subprocess.run(['git', 'ls-files', '*.py', '*.sh'], cwd=ROOT, check=True,
                         capture_output=True, text=True).stdout.split()
    return [f for f in out if not f.startswith('research/') and f not in EXEMPT
            and f != 'tools/tests/test_qemu_binary.py']


class PinnedQemu(unittest.TestCase):
    def test_no_bare_qemu_command_in_tests_or_tools(self):
        found = []
        for f in tracked_sources():
            for n, line in enumerate((ROOT / f).read_text(errors='replace').splitlines(), 1):
                if BARE.search(line):
                    found.append('%s:%d' % (f, n))
        self.assertEqual(found, [], 'use qemu_run.qemu_binary(...)')

    def test_the_pattern_finds_a_bare_command(self):
        self.assertTrue(BARE.search("cmd = ['qemu-system-x86_64', '-machine', 'q35']"))
        self.assertFalse(BARE.search("cmd = [qemu_binary('qemu-system-x86_64'), '-m']"))

    def test_binary_comes_from_the_pinned_prefix_by_default(self):
        saved = os.environ.pop('VTR_QEMU_PREFIX', None)
        try:
            if not os.access(os.path.join(qemu_run.PINNED_QEMU, 'bin', 'qemu-system-x86_64'),
                             os.X_OK):
                self.skipTest('the pinned QEMU is not built here')
            self.assertEqual(qemu_run.qemu_binary('qemu-system-x86_64'),
                             os.path.join(qemu_run.PINNED_QEMU, 'bin', 'qemu-system-x86_64'))
        finally:
            if saved is not None:
                os.environ['VTR_QEMU_PREFIX'] = saved

    def test_prefix_variable_overrides_and_a_missing_binary_exits(self):
        saved = os.environ.get('VTR_QEMU_PREFIX')
        os.environ['VTR_QEMU_PREFIX'] = '/nonexistent'
        try:
            with self.assertRaises(SystemExit):
                qemu_run.qemu_binary('qemu-system-x86_64')
        finally:
            if saved is None:
                del os.environ['VTR_QEMU_PREFIX']
            else:
                os.environ['VTR_QEMU_PREFIX'] = saved


if __name__ == '__main__':
    unittest.main()
