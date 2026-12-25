"""uProf wrapper behavior on fixture repositories, with no AMD software and no Windows."""
import contextlib
import importlib.util
import io
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

PERF = Path(__file__).resolve().parents[1] / 'perf'


def module(name, filename):
    spec = importlib.util.spec_from_file_location(name, PERF / filename)
    result = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(result)
    return result


support = module('uprof_test_support', 'vtune_support.py')
lock = module('uprof_test_lock', 'lock.py')
win_counters = module('uprof_test_win_counters', 'win_counters.py')
with mock.patch.dict(sys.modules, {'lock': lock, 'vtune_support': support,
                                   'win_counters': win_counters}):
    vtune = module('uprof_test_vtune', 'vtune.py')
    with mock.patch.dict(sys.modules, {'vtune': vtune}):
        uprof = module('uprof_test_tool', 'uprof.py')

# The sections, headings and quoting of a report by AMDuProfCLI 6.0.1520.
REPORT = r'''
PROFILE DETAILS
Profile Duration:,"4.716 seconds"

"9 HOTTEST FUNCTIONS (Sort Event - CPU_TIME)"
FUNCTION,"CPU_TIME" (seconds),Module
"only the hottest list",9.0000,"c:\x\bench.exe"

"ALL PROCESSES (Sort Event - CPU_TIME)"
PROCESS,"CPU_TIME" (seconds)
"c:\x\bench.exe (PID:12)",TOTAL
"c:\x\other-bench.exe (PID:13)",7.0000


FUNCTION SUMMARY
FUNCTION,"CPU_TIME" (seconds),MODULE
"NAMED",0.5000,C:\x\bench.exe
"ntdll.dll!0x18003c579",0.0010,c:\windows\system32\ntdll.dll
"void hot<1,2>(int,int)",1.5000,C:\x\bench.exe
'''

FAKE = r'''
import os, subprocess, sys
from pathlib import Path
a = sys.argv[1:]
where = lambda text: Path(text.replace('\\', '/'))
if a == ['--version']:
    print('uProf fixture')
elif a == ['info', '--system']:
    print('OS Details : fixture\nTBP Supported : Yes\nIBS Supported : No')
elif a[0] == 'collect':
    assert a[1:3] == ['--config', 'tbp']
    assert a[a.index('--affinity') + 1] == '3'
    assert '--elevate' not in a
    out = where(a[a.index('-o') + 1])
    out.mkdir()
    (out / 'raw.prd').write_text('raw')
    if os.environ.get('FAIL_COLLECTION'):
        sys.exit(5)
    # Like the real one, exits 0 whatever the program did.
    subprocess.run(a[a.index('-o') + 2:], env=dict(os.environ, UNDER='1'))
elif a[0] == 'report':
    out = where(a[a.index('-i') + 1])
    assert (out / 'raw.prd').exists()
    text = REPORT.replace('TOTAL', os.environ.get('TOTAL', '2.0000'))
    text = text.replace('NAMED', os.environ.get('NAMED', 'cold(char *,int)'))
    (out / 'report.csv').write_text('\ufeff' + text, encoding='utf-8')
    sys.exit(int(os.environ.get('FAIL_REPORT', '0')))
'''.replace('REPORT.', repr(REPORT) + '.')

BENCH = r'''
import os, sys
from pathlib import Path
a = sys.argv[1:]
count = a[a.index('--iterations') + 1]
if count == '0':
    for i in range(int(os.environ.get('MATCHES', '1'))):
        print(f'fixture {i}    0 iters     0 ns/op')
else:
    assert Path(sys.argv[0]).with_suffix('.pdb').read_text() == 'symbols'
    assert 'VTR_PERF_LOCK' in os.environ['WSLENV'].split(':')
    if os.environ.get('UNDER') and os.environ.get('FAIL_UNDER'):
        sys.exit(3)
    print(f'fixture 0    {count} iters     1 ns/op')
'''


def registry_text():
    """What reg.exe prints when Windows keeps every event of zen3.wprp."""
    top = 'HKEY_LOCAL_MACHINE\\SYSTEM\\ProfileSource\\Architecture:1-Family:25'
    return f'\r\n{top}\r\n    Family    REG_DWORD    0x19\r\n' + ''.join(
        f'\r\n{top}\\{name}\r\n    Interval    REG_DWORD    0x10000\r\n'
        f'    Event    REG_DWORD    {event:#x}\n    Unit    REG_DWORD    {unit:#x}\n'
        for name, (event, unit) in win_counters.defined().items())


class Fixture(unittest.TestCase):  # shared with test_win_counters.py
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        subprocess.run(['git', 'init', '-q', str(self.root)], check=True)
        (self.root / 'source').write_text('original')
        subprocess.run(['git', 'add', 'source'], cwd=self.root, check=True)
        subprocess.run(['git', '-c', 'user.name=Fixture', '-c', 'user.email=f@invalid',
                        'commit', '-qm', 'fixture'], cwd=self.root, check=True)
        self.fake = self.script('uprof', FAKE)
        self.bench = self.script('bench.exe', BENCH)
        self.bench.with_suffix('.pdb').write_text('symbols')
        self.output, self.stage = self.root / 'artifacts', self.root / 'stage'
        self.args = ['--uprof', str(self.fake), '--stage', str(self.stage), 'bench', 'sample',
                     '--cpu', '3', '--output', str(self.output),
                     '--build-dir', str(self.root / 'build'), '--binary', str(self.bench),
                     '--filter', 'fixture', '--iterations', '100', '--runs', '1']
        self.stopped = []
        for obj, name, value in [(uprof, 'ROOT', self.root), (uprof, 'windows_path', str),
                                  (uprof, 'stop_leftover', self.stopped.append),
                                  (win_counters, 'registry_text', registry_text),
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
        yield {'load_start': 0.1}

    def run_tool(self, *extra):
        stream = io.StringIO()
        with contextlib.redirect_stdout(stream), contextlib.redirect_stderr(stream):
            code = uprof.main(self.args + list(extra))
        return code, stream.getvalue()

    def fails(self, text, *extra):
        code, out = self.run_tool(*extra)
        self.assertEqual(code, 1, out)
        data = json.loads((self.output / 'sample/manifest.json').read_text())
        self.assertEqual(data['status'], 'failed')
        self.assertIn(text, data['error'])
        return data


class Capture(Fixture):
    def test_functions_are_saved_longest_first_and_the_copy_is_removed(self):
        code, out = self.run_tool()
        self.assertEqual(code, 0, out)
        data = json.loads((self.output / 'sample/manifest.json').read_text())
        self.assertEqual(data['status'], 'complete')
        self.assertEqual(data['source']['files'][str(self.bench)], support.digest(self.bench))
        self.assertIn(str(self.bench.with_suffix('.pdb')), data['source']['files'])
        self.assertEqual(data['runs'][0]['metrics']['CPU Time'], '2.000')
        rows = (self.output / 'sample/run-01/hotspots.csv').read_text().splitlines()
        self.assertEqual(len(rows), 4)
        self.assertTrue(rows[1].startswith('"void hot<1,2>(int,int)",1.5000'), rows)
        self.assertTrue((self.output / 'sample/run-01/session/raw.prd').exists())
        self.assertIn('1.5000s void hot', out)
        self.assertEqual(list(self.stage.iterdir()), [])
        self.assertEqual(self.stopped, [])

    def test_existing_label_is_preserved(self):
        self.assertEqual(self.run_tool()[0], 0)
        before = (self.output / 'sample/manifest.json').read_bytes()
        self.assertEqual(self.run_tool()[0], 1)
        self.assertEqual((self.output / 'sample/manifest.json').read_bytes(), before)

    def test_failed_collection_stops_the_program_it_may_have_left(self):
        data = self.fails('collection exited 5', '--env', 'FAIL_COLLECTION=1')
        self.assertEqual(self.stopped, [data['staged']])
        self.assertEqual(list(self.stage.iterdir()), [])

    def test_failed_report_is_failed(self):
        self.fails('report exited 8', '--env', 'FAIL_REPORT=8')

    def test_a_program_that_failed_under_uprof_is_failed(self):
        self.fails('did not finish', '--env', 'FAIL_UNDER=1')

    def test_no_samples_of_the_program_is_failed(self):
        for total in ('0.0000', 'nan'):
            with self.subTest(total=total):
                self.args[self.args.index('--output') + 1] = str(self.output) + total
                code, out = self.run_tool('--env', 'TOTAL=' + total)
                self.assertEqual(code, 1, out)

    def test_functions_without_names_are_failed(self):
        path = self.root / 'report.csv'
        path.write_text(REPORT.replace('TOTAL', '1').replace('NAMED', 'bench.exe!0x1')
                        .replace('void hot<1,2>(int,int)', 'bench.exe!0x2'))
        with self.assertRaisesRegex(ValueError, 'PDB'):
            uprof.read_report(path, 'bench.exe')

    def test_a_report_without_timer_tables_is_failed(self):
        path = self.root / 'report.csv'
        path.write_text('PROFILE DETAILS\nProfile Duration:,"1 seconds"\n')
        with self.assertRaisesRegex(ValueError, 'no timer samples'):
            uprof.read_report(path, 'bench.exe')

    def test_selection_must_match_exactly_one_benchmark(self):
        for matches in ('0', '2'):
            with self.subTest(matches=matches):
                self.args[self.args.index('--output') + 1] = str(self.output) + matches
                code, out = self.run_tool('--env', 'MATCHES=' + matches)
                self.assertEqual(code, 1, out)
                self.assertIn(f'selected {matches} benchmarks', out)

    def test_busy_machine_refuses_without_running_the_program(self):
        with mock.patch.object(lock, 'measuring', side_effect=lock.Busy('busy')):
            self.assertEqual(self.run_tool()[0], 75)
        self.assertFalse((self.output / 'sample/warmup.stdout').exists())

    def test_wrong_arguments_create_nothing(self):
        linux = self.script('bench', BENCH)
        for name, value in [('--cpu', '64'), ('--iterations', '0'), ('--binary', str(linux)),
                            ('--filter', ' '), ('--filter', 'two words')]:
            with self.subTest(name=name):
                args = self.args.copy()
                args[args.index(name) + 1] = value
                with contextlib.redirect_stderr(io.StringIO()):
                    self.assertEqual(uprof.main(args), 1)
                self.assertFalse(self.output.exists())

    def test_doctor_says_that_counters_are_refused(self):
        self.args = self.args[:4] + ['doctor']
        self.stage.mkdir()
        code, out = self.run_tool()
        self.assertEqual(code, 0, out)
        self.assertIn('TBP Supported : Yes', out)
        self.assertNotIn('IBS', out)
        self.assertIn('refuses them while WSL2', out)


class Leftover(unittest.TestCase):
    def test_only_the_staged_copy_is_stopped(self):
        with mock.patch.object(uprof, 'windows_path', lambda path: "C:\\o'x\\bench.exe"), \
                mock.patch.object(uprof.subprocess, 'run') as run:
            uprof.stop_leftover('/mnt/c/bench.exe')
        self.assertIn("Path -eq 'C:\\o''x\\bench.exe' |", run.call_args.args[0][-1])


if __name__ == '__main__':
    unittest.main()
