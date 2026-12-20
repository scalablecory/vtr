"""VTune wrapper behavior on fixture repositories, with no Intel software required."""
import contextlib
import importlib.util
import io
import json
import os
from pathlib import Path
import signal
import subprocess
import sys
import tempfile
import time
import unittest
from unittest import mock

PERF = Path(__file__).resolve().parents[1] / 'perf'


def module(name, filename):
    spec = importlib.util.spec_from_file_location(name, PERF / filename)
    result = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(result)
    return result


support = module('vtune_test_support', 'vtune_support.py')
lock = module('vtune_test_lock', 'lock.py')
with mock.patch.dict(sys.modules, {'lock': lock, 'vtune_support': support}):
    vtune = module('vtune_test_tool', 'vtune.py')

FAKE = r'''
import os, subprocess, sys
from pathlib import Path
a = sys.argv[1:]
if a == ['--version']:
    print('VTune fixture')
elif '-collect' in a:
    assert '-return-app-exitcode' in a
    assert 'sampling-mode=hw' in a
    assert 'enable-stack-collection=true' in a
    result = Path(a[a.index('-result-dir') + 1])
    result.mkdir()
    print('progress ' * 30000)
    if os.environ.get('FAIL_COLLECTION'):
        print('counter unavailable', file=sys.stderr)
        sys.exit(7)
    sys.exit(subprocess.run(a[a.index('--') + 1:]).returncode)
elif '-report' in a:
    assert '-filter' in a
    if os.environ.get('FAIL_REPORT'):
        sys.exit(8)
    if a[a.index('-report') + 1] == 'summary':
        print('Hierarchy Level,Metric Name,Metric Value')
        print('0,CPU Time,1.0')
        print('0,Instructions Retired,' + ('0' if os.environ.get('EMPTY') else '1000'))
        print('0,Collector Type,Driverless Perf system-wide sampling')
    else:
        print('Function,CPU Time')
        if os.environ.get('EMPTY_HOTSPOTS'):
            sys.exit(0)
        for i in range(50):
            print(f'function {i},0.1')
'''

BENCH = r'''
import os, sys
a = sys.argv[1:]
if a[a.index('--iterations') + 1] == '0':
    for i in range(int(os.environ.get('MATCHES', '1'))):
        print(f'fixture {i}    0 iters     0 ns/op')
else:
    assert os.environ['LC_ALL'] == 'C'
    assert os.environ['OMP_NUM_THREADS'] == '1'
    assert len(os.sched_getaffinity(0)) == 1
    print('fixed workload complete')
'''


class Capture(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        subprocess.run(['git', 'init', '-q', str(self.root)], check=True)
        (self.root / 'source').write_text('original')
        subprocess.run(['git', 'add', 'source'], cwd=self.root, check=True)
        subprocess.run(['git', '-c', 'user.name=Fixture', '-c', 'user.email=f@invalid',
                        'commit', '-qm', 'fixture'], cwd=self.root, check=True)
        self.fake = self.script('vtune', FAKE)
        self.bench = self.script('bench', BENCH)
        self.output = self.root / 'artifacts'
        self.args = ['--vtune', str(self.fake), 'bench', 'sample', '--cpu',
                     str(min(os.sched_getaffinity(0))), '--output', str(self.output),
                     '--build-dir', str(self.root / 'build'), '--cwd', str(self.root),
                     '--binary', str(self.bench), '--filter', 'fixture', '--iterations', '100',
                     '--runs', '1']
        for obj, name, value in [(vtune, 'ROOT', self.root),
                                  (lock, 'measuring', self.measuring)]:
            patch = mock.patch.object(obj, name, value)
            patch.start()
            self.addCleanup(patch.stop)

    def script(self, name, body):
        path = self.root / name
        path.write_text('#!' + sys.executable + '\n' + body)
        path.chmod(0o755)
        return path

    @contextlib.contextmanager
    def measuring(self, *args, **kwargs):
        info = {'load_start': 0.1}
        yield info
        info['load_end'] = 0.2

    def run_tool(self, extra=()):
        stream = io.StringIO()
        with contextlib.redirect_stdout(stream), contextlib.redirect_stderr(stream):
            code = vtune.main(self.args + list(extra))
        return code, stream.getvalue()

    def manifest(self):
        return json.loads((self.output / 'sample/manifest.json').read_text())

    def test_collection_saves_provenance_and_bounds_context(self):
        code, out = self.run_tool()
        self.assertEqual(code, 0, out)
        self.assertLess(len(out), 1800)
        data = self.manifest()
        self.assertEqual(data['status'], 'complete')
        self.assertEqual(data['workload'][data['workload'].index('--iterations') + 1], '100')
        self.assertEqual(data['source']['files'][str(self.bench)], support.digest(self.bench))
        self.assertEqual(data['lock']['load_end'], 0.2)
        log = self.output / 'sample/run-01/collection.stdout'
        self.assertGreater(log.stat().st_size, 200000)
        self.assertEqual(data['runs'][0]['metrics']['Instructions Retired'], '1000')
        output = io.StringIO()
        with contextlib.redirect_stdout(output):
            support.show(self.output / 'sample', 2)
        self.assertIn('function 1', output.getvalue())
        self.assertNotIn('function 2', output.getvalue())

    def test_existing_label_is_preserved(self):
        self.assertEqual(self.run_tool()[0], 0)
        before = (self.output / 'sample/manifest.json').read_bytes()
        self.assertEqual(self.run_tool()[0], 1)
        self.assertEqual((self.output / 'sample/manifest.json').read_bytes(), before)

    def test_collection_failure_stays_failed(self):
        code, out = self.run_tool(['--env', 'FAIL_COLLECTION=1'])
        self.assertEqual(code, 1, out)
        self.assertEqual(self.manifest()['status'], 'failed')
        self.assertIn('exited 7', self.manifest()['error'])
        self.assertFalse((self.output / 'sample/run-01/summary.csv').exists())

    def test_report_failure_stays_failed(self):
        self.assertEqual(self.run_tool(['--env', 'FAIL_REPORT=1'])[0], 1)
        self.assertEqual(self.manifest()['status'], 'failed')

    def test_zero_instruction_report_is_rejected(self):
        self.assertEqual(self.run_tool(['--env', 'EMPTY=1'])[0], 1)
        self.assertIn('no CPU samples', self.manifest()['error'])

    def test_empty_attribution_report_is_rejected(self):
        self.assertEqual(self.run_tool(['--env', 'EMPTY_HOTSPOTS=1'])[0], 1)
        self.assertIn('no attributed hotspots', self.manifest()['error'])

    def test_selection_must_match_exactly_one_benchmark(self):
        for matches in ('0', '2'):
            with self.subTest(matches=matches):
                self.args[self.args.index('sample')] = 'sample' + matches
                code, out = self.run_tool(['--env', 'MATCHES=' + matches])
                self.assertEqual(code, 1, out)
                self.assertFalse((self.output / ('sample' + matches) / 'run-01').exists())
                self.args[self.args.index('sample' + matches)] = 'sample'

    def test_busy_machine_refuses_without_running_workload(self):
        with mock.patch.object(lock, 'measuring', side_effect=lock.Busy('busy')):
            self.assertEqual(self.run_tool()[0], 75)
        self.assertEqual(self.manifest()['status'], 'refused')
        self.assertFalse((self.output / 'sample/warmup.stdout').exists())

    def test_input_modification_during_collection_is_rejected(self):
        path = self.root / 'input'
        path.write_text('before')
        original = vtune.collect

        def changing(*args):
            original(*args)
            path.write_text('after')

        with mock.patch.object(vtune, 'collect', changing):
            self.assertEqual(self.run_tool(['--input', str(path)])[0], 1)
        self.assertIn('input changed', self.manifest()['error'])

    def test_run_preserves_argv_and_nonzero_workload_exit(self):
        self.args[2] = 'run'
        self.args = self.args[:self.args.index('--binary')] + ['--runs', '1']
        code, out = self.run_tool(['--', sys.executable, '-c', 'import sys; sys.exit(9)'])
        self.assertEqual(code, 1, out)
        self.assertIn('warmup exited 9', self.manifest()['error'])

    def test_invalid_values_do_not_create_output(self):
        for name, value in [('--cpu', '-1'), ('--iterations', '0')]:
            args = self.args.copy()
            args[args.index(name) + 1] = value
            with contextlib.redirect_stderr(io.StringIO()):
                self.assertEqual(vtune.main(args), 1)
            self.assertFalse(self.output.exists())


class Processes(unittest.TestCase):
    def test_nonfinite_summary_is_rejected(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / 'summary.csv'
            for cpu, instructions in [('nan', '1000'), ('1', 'inf')]:
                with self.subTest(cpu=cpu, instructions=instructions):
                    path.write_text(
                        'Metric Name,Metric Value\n'
                        f'CPU Time,{cpu}\n'
                        f'Instructions Retired,{instructions}\n'
                        'Collector Type,Driverless Perf system-wide sampling\n')
                    with self.assertRaises(ValueError):
                        support.read_summary(path)

    def test_timeout_kills_collector_group_and_reaps_parent(self):
        with tempfile.TemporaryDirectory() as folder:
            directory = Path(folder)
            # Retain the parent-acquired object to verify that execute reaps it.
            cmd = [sys.executable, '-c', 'import time; time.sleep(30)']
            real_popen = subprocess.Popen
            children = []

            def popen(*args, **kwargs):
                process = real_popen(*args, **kwargs)
                children.append(process)
                return process

            with mock.patch.object(subprocess, 'Popen', popen):
                with self.assertRaises(subprocess.TimeoutExpired):
                    support.execute(cmd, directory, 'timeout', 0.05, os.environ, folder)
            self.assertIsNotNone(children[0].returncode)
            self.assertLess(children[0].returncode, 0)

    def test_timeout_stops_descendant(self):
        self.shutdown_tree('timeout')

    def test_sigterm_stops_collector_and_descendant(self):
        self.shutdown_tree('term')

    def shutdown_tree(self, mode):
        tree = (
            "import os, subprocess, sys, time; from pathlib import Path; "
            "Path('parent.pid').write_text(str(os.getpid())); "
            "subprocess.Popen([sys.executable, '-c', "
            "\"import os,time; from pathlib import Path; "
            "Path('child.pid').write_text(str(os.getpid())); time.sleep(30)\"]); "
            "time.sleep(30)"
        )
        support_path = str(PERF / 'vtune_support.py')
        wrapper = (
            "import importlib.util, os; from pathlib import Path; "
            f"s=importlib.util.spec_from_file_location('support', {support_path!r}); "
            "m=importlib.util.module_from_spec(s); s.loader.exec_module(m); "
            f"m.execute({[sys.executable, '-c', tree]!r}, Path.cwd(), 'tree', "
            f"{0.8 if mode == 'timeout' else 20}, os.environ, str(Path.cwd()))"
        )
        with tempfile.TemporaryDirectory() as folder:
            directory = Path(folder)
            controller = subprocess.Popen([sys.executable, '-c', wrapper], cwd=folder,
                                          stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            try:
                deadline = time.monotonic() + 5
                while not (directory / 'child.pid').exists() and time.monotonic() < deadline:
                    time.sleep(0.01)
                self.assertTrue((directory / 'child.pid').exists(), 'child was never started')
                if mode == 'term':
                    controller.send_signal(signal.SIGTERM)
                controller.wait(timeout=5)
                deadline = time.monotonic() + 1
                while self.tree_alive(directory) and time.monotonic() < deadline:
                    time.sleep(0.01)
                self.assertFalse(self.tree_alive(directory), 'collector or child survived')
            finally:
                # Independent cleanup also bounds broken mutants that omit killpg.
                for path in directory.glob('*.pid'):
                    try:
                        os.kill(int(path.read_text()), signal.SIGKILL)
                    except ProcessLookupError:
                        pass
                if controller.poll() is None:
                    controller.kill()
                controller.wait()

    @staticmethod
    def tree_alive(directory):
        for path in directory.glob('*.pid'):
            stat = Path('/proc', path.read_text(), 'stat')
            try:
                if stat.read_text().rsplit(')', 1)[1].split()[0] != 'Z':
                    return True
            except FileNotFoundError:
                pass
        return False


if __name__ == '__main__':
    unittest.main()
