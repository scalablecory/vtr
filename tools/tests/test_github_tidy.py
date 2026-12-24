"""Run the production checks job commands on a cold fixture, without installing tools."""
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]


class ColdChecks(unittest.TestCase):
    def test_setup_cross_installs_aarch64_headers_without_qemu11(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / 'tools/ci').mkdir(parents=True)
            shutil.copy(ROOT / 'tools/ci/setup-github.sh', root / 'tools/ci/setup-github.sh')
            (root / 'sudo').write_text(
                '#!/bin/sh\n'
                'if [ "$2" = install ]; then printf "%s\\n" "$*"; exit 71; fi\n')
            (root / 'sudo').chmod(0o755)
            result = subprocess.run(['sh', str(root / 'tools/ci/setup-github.sh'),
                                     '--cross', '--peers'], capture_output=True, text=True,
                                    env={**os.environ, 'PATH': str(root) + ':/usr/bin:/bin'})
            self.assertEqual(result.returncode, 71)
            packages = result.stdout.split()
            for package in 'g++-aarch64-linux-gnu qemu-system-x86 ovmf dnsmasq'.split():
                self.assertIn(package, packages)
            self.assertNotIn('libpixman-1-dev', packages)
            self.assertIn('valgrind', packages)
            self.assertIn('tcpdump', packages)
            host = subprocess.run(['sh', str(root / 'tools/ci/setup-github.sh')],
                                  capture_output=True, text=True,
                                  env={**os.environ, 'PATH': str(root) + ':/usr/bin:/bin'})
            self.assertEqual(host.returncode, 71)
            self.assertIn('valgrind', host.stdout.split())
            self.assertIn('g++-aarch64-linux-gnu', host.stdout.split())
            self.assertIn('python3-numpy', host.stdout.split())
            self.assertIn('python3-scipy', host.stdout.split())
            self.assertNotIn('tcpdump', host.stdout.split())

    def run_job(self, fail=''):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / 'tools/ci').mkdir(parents=True)
            for name in ('ci/prepare-tidy.py', 'tidy_profiles.py'):
                shutil.copy(ROOT / 'tools' / name, root / 'tools' / name)
            mapping = {}
            exec((root / 'tools/tidy_profiles.py').read_text(), mapping)
            profiles = sorted(set(mapping['TIDY_CROSS'].values()) | {'linux-clang'})
            (root / 'CMakeLists.txt').write_text(
                'cmake_minimum_required(VERSION 3.20)\nproject(tiny CXX)\n'
                'set(CMAKE_EXPORT_COMPILE_COMMANDS ON)\nadd_library(tiny OBJECT tiny.cpp)\n')
            (root / 'tiny.cpp').write_text('int tiny;\n')
            (root / 'CMakePresets.json').write_text(json.dumps({
                'version': 3, 'configurePresets': [
                    {'name': p, 'generator': 'Ninja', 'binaryDir': '${sourceDir}/build/' + p}
                    for p in profiles]}))
            # Only the installer and heavyweight Clang/Tidy commands are stand-ins.
            # The workflow invokes the actual metadata helper with real CMake from /.
            (root / 'tools/ci/setup-github.sh').write_text(
                '#!/bin/sh\nset -eu\nprintf "%s\\n" "$*" > installed\n')
            (root / 'tools/ci.sh').write_text(
                '#!/bin/sh\nset -eu\n'
                'case "$*" in\n'
                '*--only\\ format,*) exit 0;;\n'
                '*--only\\ linux-clang*)\n'
                + ('exit 1\n' if fail == 'contracts' else '') +
                'cmake --preset linux-clang >/dev/null\npwd > contracts\n;;\n'
                '*)\ntouch tidy-attempted\n'
                'test "$(cat installed)" = "--peers --cross --ordinary"\n'
                'test "$(cat contracts)" = "$PWD"\n'
                + ''.join('test -f build/' + p + '/compile_commands.json\n' for p in profiles)
                + 'touch tidy-ran\n;;\nesac\n')
            for script in ('tools/ci.sh', 'tools/ci/setup-github.sh'):
                (root / script).chmod(0o755)
            if fail == 'configure':
                with (root / 'CMakeLists.txt').open('a') as output:
                    output.write('if(NOT CMAKE_BINARY_DIR MATCHES "linux-clang$")\n'
                                 'message(FATAL_ERROR "fixture")\nendif()\n')
            workflow = (ROOT / '.github/workflows/ci.yml').read_text()
            checks = workflow.split('  checks:\n')[1].split('  lint:\n')[0]
            commands = re.findall(r'^      - run: (.+)$', checks, re.M)
            script = 'set -e\ncd ' + str(root) + '\n' + '\n'.join(commands)
            result = subprocess.run(['sh', '-c', script], cwd='/', capture_output=True, text=True)
            return result.returncode, (root / 'tidy-attempted').exists(), result.stderr

    def test_cold_job_prepares_profiles_and_same_checkout_contracts(self):
        code, ran, error = self.run_job()
        self.assertEqual(code, 0, error)
        self.assertTrue(ran)

    def test_contract_failure_stops_tidy(self):
        code, ran, _ = self.run_job('contracts')
        self.assertNotEqual(code, 0)
        self.assertFalse(ran)

    def test_configure_failure_stops_tidy(self):
        code, ran, _ = self.run_job('configure')
        self.assertNotEqual(code, 0)
        self.assertFalse(ran)

    def test_full_clang_coverage_moves_without_duplicate(self):
        workflow = (ROOT / '.github/workflows/ci.yml').read_text()
        matrix = re.search(r'stage: \[(.*?)\]', workflow)[1].split(', ')
        self.assertNotIn('linux-clang', matrix)
        self.assertEqual(workflow.count('last-line --only linux-clang --budget 13000'), 1)


if __name__ == '__main__':
    unittest.main()
