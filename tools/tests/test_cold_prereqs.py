"""Exercise production prerequisite commands in owned trees with failing boundaries."""
import os
import itertools
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]


class ColdPrerequisites(unittest.TestCase):
    def test_python_probe_rejects_inclusion_in_build_before_discovery(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / 'FindPython3.cmake').write_text(
                'message(FATAL_ERROR "discovery was reached")\n')
            (root / 'CMakeLists.txt').write_text(
                'cmake_minimum_required(VERSION 3.28)\nproject(probe NONE)\n'
                'include("' + str(ROOT / 'tools/ci/check-python.cmake') + '")\n')
            result = subprocess.run(['cmake', '-S', tmp, '-B', str(root / 'build'),
                                     '-DCMAKE_MODULE_PATH=' + tmp],
                                    capture_output=True, text=True)
            self.assertNotEqual(result.returncode, 0)
            self.assertIn('must run with cmake -P', result.stderr)
            self.assertNotIn('discovery was reached', result.stderr)

    def test_corpus_pin_and_fetch_failure(self):
        for failure in ('', 'fetch', 'identity'):
            with self.subTest(failure=failure), tempfile.TemporaryDirectory() as tmp:
                root = Path(tmp)
                git = root / 'git'
                git.write_text('#!/bin/sh\nset -eu\n'
                               'echo "$*" >> "$HOME/commands"\n'
                               'if [ "$1" = init ]; then mkdir -p "$3"; exit; fi\n'
                               'dest=$2; shift 2\ncase "$1" in\n'
                               'fetch) ' + ('exit 71' if failure == 'fetch' else ':') + ';;\n'
                               'checkout) mkdir "$dest/raw-data"; touch "$dest/LICENSE";;\n'
                               'rev-parse) echo ' + ('wrong' if failure == 'identity' else
                                   '8a1406e7d14bfcb6c046021f13cc15cfb162726d') + ';;\nesac\n')
                git.chmod(0o755)
                result = subprocess.run(['sh', str(ROOT / 'tools/interop/fetch-hpack.sh')],
                                        capture_output=True, text=True,
                                        env={**os.environ, 'HOME': tmp,
                                             'PATH': tmp + ':/usr/bin:/bin'})
                self.assertEqual(result.returncode == 0, not failure, result.stderr)
                self.assertEqual((root / '.local/opt/hpack-test-case/raw-data').exists(),
                                 not failure)
                self.assertIn('https://github.com/http2jp/hpack-test-case.git '
                              '8a1406e7d14bfcb6c046021f13cc15cfb162726d',
                              (root / 'commands').read_text())

    def test_extracted_ntpc_colocation_and_missing_library_failure(self):
        for missing in (False, True):
            with self.subTest(missing=missing), tempfile.TemporaryDirectory() as tmp:
                root = Path(tmp)
                (root / 'tools/interop').mkdir(parents=True)
                shutil.copy(ROOT / 'tools/interop/fetch-ntpsec.sh', root / 'tools/interop')
                scripts = {
                    'apt-get': 'touch package.deb\n',
                    'dpkg': 'mkdir -p root/usr/lib/python3/dist-packages/ntp '
                            'root/usr/lib/fixture-triplet/ntp root/usr/sbin\n'
                            'cp "$HOME/ntpc.py" root/usr/lib/python3/dist-packages/ntp/\n'
                            'touch root/usr/lib/python3/dist-packages/ntp/__init__.py\n'
                            'cp "$HOME/ntpd" root/usr/sbin/\n' +
                            ('' if missing else 'echo library > '
                             'root/usr/lib/fixture-triplet/ntp/libntpc.so\n'),
                    'ntpd': 'echo daemon-ready\n',
                }
                for name, body in scripts.items():
                    path = root / name
                    path.write_text('#!/bin/sh\nset -eu\n' + body)
                    path.chmod(0o755)
                (root / 'ntpc.py').write_text(
                    'from pathlib import Path\n'
                    'assert Path(__file__).with_name("libntpc.so").read_text() == "library\\n"\n')
                result = subprocess.run(['sh', 'tools/interop/fetch-ntpsec.sh'], cwd=root,
                                        capture_output=True, text=True,
                                        env={**os.environ, 'HOME': tmp,
                                             'PATH': tmp + ':/usr/bin:/bin'})
                self.assertEqual(result.returncode == 0, not missing, result.stderr)
                self.assertEqual('daemon-ready' in result.stdout, not missing)

    def test_setup_profiles_and_fail_fast(self):
        options = ('--peers', '--cross', '--qemu11', '--ordinary')
        for bits in itertools.product((False, True), repeat=4):
            flags = [flag for flag, selected in zip(options, bits) if selected]
            for failure in ('', 'cmake', 'corpus', 'ordinary'):
                if failure == 'ordinary' and '--ordinary' not in flags:
                    continue
                with self.subTest(flags=flags, failure=failure), \
                        tempfile.TemporaryDirectory() as tmp:
                    root = Path(tmp)
                    (root / 'tools/ci').mkdir(parents=True)
                    shutil.copy(ROOT / 'tools/ci/setup-github.sh', root / 'tools/ci')
                    scripts = {
                        'sudo': 'echo "sudo $*" >> "$HOME/log"\n',
                        'cmake': 'echo python >> "$HOME/log"\n'
                                 + ('exit 72\n' if failure == 'cmake' else ''),
                        'tools/interop/fetch-hpack.sh': 'echo corpus >> "$HOME/log"\n'
                                 + ('exit 73\n' if failure == 'corpus' else ''),
                        'tools/interop/fetch-ntpsec.sh': 'echo ntp >> "$HOME/log"\n',
                        'tools/interop/fetch-ordinary.sh': 'echo ordinary >> "$HOME/log"\n'
                                 + ('exit 75\n' if failure == 'ordinary' else ''),
                        'tools/qemu/build-qemu.sh': 'echo qemu >> "$HOME/log"\n',
                        # Stop at the cross-only network boundary.
                        'docker': 'echo cross >> "$HOME/log"\nexit 74\n',
                    }
                    for name, body in scripts.items():
                        path = root / name
                        path.parent.mkdir(parents=True, exist_ok=True)
                        path.write_text('#!/bin/sh\nset -eu\n' + body)
                        path.chmod(0o755)
                    result = subprocess.run(['sh', 'tools/ci/setup-github.sh', *flags],
                                            cwd=root, capture_output=True, text=True,
                                            env={**os.environ, 'HOME': tmp,
                                                 'PATH': tmp + ':/usr/bin:/bin'})
                    log = (root / 'log').read_text().splitlines()
                    expected = 72 if failure == 'cmake' else 73 if failure == 'corpus' else \
                        75 if failure == 'ordinary' else \
                        74 if '--cross' in flags else 0
                    self.assertEqual(result.returncode, expected, result.stderr)
                    self.assertIn('python', log)
                    self.assertEqual('corpus' in log, failure != 'cmake')
                    self.assertEqual('ordinary' in log, '--ordinary' in flags
                                     and failure not in ('cmake', 'corpus'))
                    packages = log[1].split()
                    for package in ('openssl', 'python3-venv'):
                        self.assertEqual(package in packages, '--ordinary' in flags
                                         or (package == 'python3-venv' and '--qemu11' in flags))
                    self.assertEqual('qemu' in log, '--qemu11' in flags and not failure)
                    self.assertEqual('ntp' in log, '--peers' in flags and not failure)

    def test_python_probe_uses_discovered_interpreter_and_rejects_import_failure(self):
        for failure in (False, True):
            with self.subTest(failure=failure), tempfile.TemporaryDirectory() as tmp:
                root = Path(tmp)
                (root / 'FindPython3.cmake').write_text(
                    'set(Python3_EXECUTABLE "' + str(root / 'python') + '")\n')
                python = root / 'python'
                python.write_text('#!/bin/sh\nprintf "%s\\n" "$*" > "' +
                                  str(root / 'called') + '"\nexit ' +
                                  ('71' if failure else '0') + '\n')
                python.chmod(0o755)
                result = subprocess.run(['cmake', '-DCMAKE_MODULE_PATH=' + tmp, '-P',
                                         str(ROOT / 'tools/ci/check-python.cmake')],
                                        capture_output=True, text=True)
                self.assertEqual(result.returncode == 0, not failure, result.stderr)
                self.assertIn('import sys, numpy', (root / 'called').read_text())


if __name__ == '__main__':
    unittest.main()
