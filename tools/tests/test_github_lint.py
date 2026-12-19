"""Execute lint workflow selection in cold trees; installers and Tidy are boundaries."""
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]


class ColdLint(unittest.TestCase):
    def run_job(self, failure=''):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            shutil.copytree(ROOT / 'tools', root / 'tools',
                            ignore=shutil.ignore_patterns('__pycache__', 'tests'))
            (root / 'cmake').mkdir()
            shutil.copy(ROOT / 'cmake/registry.json', root / 'cmake/registry.json')
            # Fixture sources have no inherited production naming debt.
            (root / 'tools/lint/ratchet.json').write_text('{}\n')
            mapping = {}
            exec((root / 'tools/tidy_profiles.py').read_text(), mapping)
            units = {prefix + 'machine.cpp' if prefix.endswith('/') else prefix: profile
                     for prefix, profile in mapping['TIDY_CROSS'].items()}
            units['libraries/fixture/src/host.cpp'] = 'linux-clang'
            profiles = sorted(set(units.values()))
            for unit in units:
                path = root / unit
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_text('int fixture;\n')
            header = root / 'hal/cortex_m/include/vtr/fixture.hpp'
            header.parent.mkdir(parents=True)
            header.write_text('// Fixture declaration.\n#pragma once\n')
            consumer = 'hal/cortex_m/src/consumer.cpp'
            (root / consumer).write_text('int consumer;\n')
            unrelated = root / 'libraries/unrelated/src/untouched.cpp'
            unrelated.parent.mkdir(parents=True)
            unrelated.write_text('int untouched;\n')
            (root / 'CMakeLists.txt').write_text(
                'cmake_minimum_required(VERSION 3.20)\nproject(fixture CXX)\n'
                'set(CMAKE_EXPORT_COMPILE_COMMANDS ON)\n'
                'file(GLOB_RECURSE units libraries/*.cpp hal/*.cpp)\n'
                'add_library(fixture OBJECT ${units})\n')
            (root / 'CMakePresets.json').write_text(json.dumps({
                'version': 3, 'configurePresets': [
                    {'name': p, 'generator': 'Ninja', 'binaryDir': '${sourceDir}/build/' + p,
                     'cacheVariables': {'CMAKE_CXX_COMPILER': str(root / 'compiler' / p)}}
                    for p in profiles],
                'buildPresets': [{'name': p, 'configurePreset': p} for p in profiles]}))
            boundary = root / 'boundary'
            boundary.mkdir()
            installer = root / 'tools/ci/setup-github.sh'
            installer.write_text(
                '#!/bin/sh\nset -eu\n' + ('exit 71\n' if failure == 'install' else '') +
                'mkdir -p compiler\n'
                'ln -s /usr/bin/g++-14 compiler/linux-clang\n'
                'case " $* " in *" --cross "*)\n' +
                ''.join('ln -s /usr/bin/g++-14 compiler/' + p + '\n'
                        for p in profiles if p != 'linux-clang'
                        and not (failure == 'compiler' and p == 'qemu-cortex-m')) +
                ';; esac\n')
            installer.chmod(0o755)
            formatter = boundary / 'clang-format-20'
            formatter.write_text('#!/bin/sh\nset -eu\n' + ''.join(
                'test -f build/' + p + '/compile_commands.json\n'
                for p in profiles if p != 'linux-clang'))
            formatter.chmod(0o755)
            tidy = boundary / 'clang-tidy-20'
            tidy.write_text(
                '#!/usr/bin/python3\nimport json, pathlib, sys\n'
                'args = sys.argv[1:]\np = args[args.index("-p") + 1]\n'
                'db = json.loads(pathlib.Path(p, "compile_commands.json").read_text())\n'
                'assert all("/compiler/" in row["command"] for row in db)\n'
                'with open("observed", "a") as out:\n'
                '    for unit in args:\n'
                '        if unit.endswith(".cpp"): out.write(p + " " + unit + "\\n")\n'
                + ('sys.exit(72)\n' if failure == 'tidy' else '')
                + ('if any(a.endswith("host.cpp") for a in args): sys.exit(73)\n'
                   if failure == 'event' else '')
                + ('marker = pathlib.Path("smoke-failed")\n'
                   'if not marker.exists():\n'
                   '    marker.touch()\n    sys.exit(74)\n'
                   if failure == 'smoke' else ''))
            tidy.chmod(0o755)
            def git(*args):
                return subprocess.check_output(['git', *args], cwd=root, text=True).strip()
            git('init', '-q')
            git('add', '.')
            git('-c', 'user.name=fixture', '-c', 'user.email=fixture@example.org',
                'commit', '-qm', 'baseline')
            before = git('rev-parse', 'HEAD')
            for unit in units:
                (root / unit).write_text('int changed;\n')
            header.write_text('// Changed fixture declaration.\n#pragma once\n')
            units[consumer] = 'qemu-cortex-m'
            git('add', '.')
            git('-c', 'user.name=fixture', '-c', 'user.email=fixture@example.org',
                'commit', '-qm', 'changed native sources')
            workflow = (ROOT / '.github/workflows/ci.yml').read_text().split('  lint:\n')[1]
            commands = re.findall(r'^      - run: (.+)$', workflow, re.M)
            selection = workflow.split('        run: |\n')[1]
            script = 'set -e\n' + '\n'.join(commands) + '\n' + selection
            result = subprocess.run(['sh', '-c', script], cwd=root, capture_output=True,
                                    text=True, env={**os.environ, 'HOME': tmp,
                                    'BEFORE': before, 'VTR_TIDY_JOBS': '1',
                                    'PATH': str(boundary) + ':/usr/bin:/bin'})
            observed = (root / 'observed').read_text().splitlines() \
                if (root / 'observed').exists() else []
            expected = ['build/' + p + ' ' + u for u, p in units.items()]
            expected += ['build/' + units[u] + ' ' + u for u in (
                'hal/x86_64/src/machine.cpp', 'hal/aarch64/src/machine.cpp',
                'hal/cortex_m/src/machine.cpp', 'hal/riscv/src/machine.cpp')]
            return result, sorted(observed), sorted(expected)

    def test_cold_native_selection(self):
        result, observed, expected = self.run_job()
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual(observed, expected)

    def test_failures_propagate(self):
        for failure in ('install', 'compiler', 'tidy', 'event', 'smoke'):
            with self.subTest(failure=failure):
                result, observed, _ = self.run_job(failure)
                self.assertNotEqual(result.returncode, 0, result.stdout + result.stderr)
                if failure in ('install', 'compiler'):
                    self.assertEqual(observed, [])
                else:
                    self.assertTrue(observed)


if __name__ == '__main__':
    unittest.main()
