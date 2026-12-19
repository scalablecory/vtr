"""Execute CI bootstrap/capture with fixture installers; never provision the host."""
import importlib.util
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
WORKFLOW = ROOT / '.github/workflows/ci.yml'


class GithubKvm(unittest.TestCase):
    def test_bootstrap_cache_hit_miss_and_failure(self):
        workflow = WORKFLOW.read_text().split('  checks:\n')[0]
        setup = re.search(r'      - run: (tools/ci/setup-github.sh .+)', workflow)[1]
        expression = "${{ matrix.stage == 'kvm-x86_64' && '--qemu11' || '' }}"
        cache = re.search(r"      - if: matrix.stage == 'kvm-x86_64'\n"
                          r'        uses: actions/cache@v4\n        with:\n'
                          r'          path: (.+)\n          key: (.+)', workflow)
        self.assertIsNotNone(cache)
        self.assertLess(cache.start(), workflow.index('      - run: ' + setup))
        self.assertIn("hashFiles('tools/qemu/build-qemu.sh')", cache[2])
        nightly = (ROOT / '.github/workflows/scheduled.yml').read_text()
        for value in cache.groups():
            self.assertIn(value, nightly)
        for stage, hit, fail in [('linux-gcc', False, False),
                                 ('kvm-x86_64', True, False),
                                 ('kvm-x86_64', False, False),
                                 ('kvm-x86_64', False, True)]:
            with self.subTest(stage=stage, hit=hit, fail=fail), \
                    tempfile.TemporaryDirectory() as tmp:
                root = Path(tmp)
                for directory in ('tools/ci', 'tools/qemu', 'tools/interop', 'bin'):
                    (root / directory).mkdir(parents=True)
                shutil.copy(ROOT / 'tools/ci/setup-github.sh', root / 'tools/ci')
                # Package installer, network peers and source builder are boundaries.
                # Production setup and workflow command selection are executed.
                scripts = {
                    'bin/sudo': '#!/bin/sh\nexit 0\n',
                    'bin/cmake': '#!/bin/sh\nexit 0\n',
                    'tools/interop/fetch-hpack.sh': '#!/bin/sh\nexit 0\n',
                    'tools/interop/fetch-ordinary.sh': '#!/bin/sh\ntouch "$HOME/ordinary"\n',
                    'tools/interop/fetch-ntpsec.sh': '#!/bin/sh\nexit 0\n',
                    'tools/qemu/build-qemu.sh': '#!/bin/sh\nset -eu\n'
                    'test -f "$HOME/cache-restored"\n'
                    'if test -f "$HOME/pinned/bin/qemu-system-x86_64"; then exit 0; fi\n'
                    + ('exit 71\n' if fail else
                       'mkdir -p "$HOME/pinned/bin"\n'
                       'touch "$HOME/pinned/bin/qemu-system-x86_64"\n')}
                for name, content in scripts.items():
                    (root / name).write_text(content)
                    (root / name).chmod(0o755)
                prefix = root / cache[1].replace('~/', '')
                # The mock builder's output is linked to the workflow's exact prefix.
                self.assertEqual(str(prefix.relative_to(root)), '.local/opt/qemu-11.1.4')
                prefix.mkdir(parents=True)
                (root / 'pinned').symlink_to(prefix, target_is_directory=True)
                (root / 'cache-restored').touch()
                if hit:
                    (prefix / 'bin').mkdir()
                    (prefix / 'bin/qemu-system-x86_64').touch()
                command = setup.replace(expression, '--qemu11' if stage == 'kvm-x86_64'
                                        else '')
                command = command.replace(
                    "${{ matrix.stage == 'linux-gcc' && '--ordinary' || '' }}",
                    '--ordinary' if stage == 'linux-gcc' else '')
                result = subprocess.run(['sh', '-ec', command + '\ntouch validated'],
                                        cwd=root, capture_output=True, text=True,
                                        env={**os.environ, 'HOME': str(root),
                                             'PATH': str(root / 'bin') + ':/usr/bin:/bin'})
                self.assertEqual(result.returncode, 71 if fail else 0, result.stderr)
                self.assertEqual((root / 'validated').exists(), not fail)
                self.assertEqual((root / 'ordinary').exists(), stage == 'linux-gcc')
                self.assertEqual((prefix / 'bin/qemu-system-x86_64').exists(),
                                 stage == 'kvm-x86_64' and not fail)

    def test_failed_stage_complete_output_is_selected_for_publication(self):
        spec = importlib.util.spec_from_file_location('ci_capture', ROOT / 'tools/ci/run.py')
        ci = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(ci)
        # Include context outside excerpt matches, well beyond its 15-line cap.
        diagnostic = 'original assertion context\n' + 'unfiltered context\n' * 100
        diagnostic += 'AssertionError: expected stale custom output\n'
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            log = root / 'build/ci-logs/ci-deps.log'
            log.parent.mkdir(parents=True)
            code, late = ci.run_cmd([sys.executable, '-c',
                                    'import sys; print(' + repr(diagnostic)
                                    + ', end=""); sys.exit(1)'], str(log), 10, cwd=root)
            self.assertEqual((code, late), (1, False))
            self.assertTrue(log.read_text().endswith(diagnostic))
            workflow = WORKFLOW.read_text()
            for job in ('outer', 'checks'):
                # Split on the next job, not indentation inside the step.
                block = workflow.split('  ' + job + ':\n')[1]
                block = re.split(r'^  [a-z]+:\n', block, flags=re.M)[0]
                artifact = re.search(r'      - if: failure\(\)\n'
                                     r'        uses: actions/upload-artifact@v4\n'
                                     r'        with:\n          name: .+\n'
                                     r'          if-no-files-found: ignore\n'
                                     r'          path: \|\n((?:            .+\n)+)', block)
                self.assertIsNotNone(artifact, job)
                paths = artifact[1].split()
                selected = [p for pattern in paths for p in root.glob(pattern)]
                self.assertTrue(any(p == log.parent or p == log for p in selected))
                self.assertIn('build/*/Testing/Temporary/LastTest.log', paths)
                self.assertIn('build/ci-state/*.xml', paths)
                self.assertNotIn('continue-on-error', block)


if __name__ == '__main__':
    unittest.main()
