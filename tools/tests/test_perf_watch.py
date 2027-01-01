"""The profilers on a program that runs already: tools/perf/sampling.py, and watch() of uprof.py and
vtune.py, over stand-ins for uProf and VTune. Mutations: tools/tests/perf_watch_mutations.json."""
import importlib.util
import os
from pathlib import Path
import struct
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


support = module('watch_test_support', 'vtune_support.py')
with mock.patch.dict(sys.modules, {'lock': module('watch_test_lock', 'lock.py'),
                                   'vtune_support': support,
                                   'win_counters': module('watch_test_win', 'win_counters.py')}):
    vtune = module('watch_test_vtune', 'vtune.py')
    with mock.patch.dict(sys.modules, {'vtune': vtune}):
        uprof = module('watch_test_uprof', 'uprof.py')
sampling = module('watch_test_sampling', 'sampling.py')

# As uProf 6.0.1520 writes it: a quote within a name, and the long path of a process cut.
REPORT = r'''
"ALL PROCESSES (Sort Event - CPU_TIME)"
PROCESS,"CPU_TIME" (seconds)
"\\wsl.localhost\a\long\path\sho (PID:12)",1.0000

FUNCTION SUMMARY
FUNCTION,"CPU_TIME" (seconds),MODULE
"field<fixed_string<2>{"id"}> ask(int,char)",0.5000,C:\x\shop.exe
"ntdll.dll!0x18003c579",0.2000,c:\windows\system32\ntdll.dll
"ntdll.dll!0x18003c999",0.1000,c:\windows\system32\ntdll.dll
"send(void)",0.2000,C:\x\shop.exe
'''
UPROF = r'''
import sys, time
from pathlib import Path
a = sys.argv[1:]
where = Path(a[a.index('-o' if a[0] == 'collect' else '-i') + 1].replace('\\', '/'))
if a[0] == 'collect':
    assert a[1:] == ['--config', 'tbp', '-p', '12', '-d', '2', '-o', a[-1]], a
    where.mkdir()
    (where / 'raw.prd').write_text('raw')
else:
    (where / 'report.csv').write_text(REPORT)
sys.exit(EXIT)
'''
VTUNE = r'''
import sys
from pathlib import Path
a = sys.argv[1:]
if a[0] == '-collect':
    assert 'sampling-mode=hw' in a, a
    assert a[a.index('-target-pid') + 1] == '12' and a[a.index('-duration') + 1] == '2', a
    Path(a[a.index('-result-dir') + 1]).mkdir()
else:
    assert a[a.index('-filter') + 1] == 'process=shop' and Path(a[a.index('-r') + 1]).is_dir()
    if a[1] == 'summary':
        print('Metric Name,Metric Value\nCollector Type,Driverless Perf\nCPU Time,1.5\n'
              'Instructions Retired,9')
    else:
        print('Function,CPU Time,Module\nsend,0.5,libc\nask,1.0,shop')
'''


class Folder(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.out = self.root / 'out'
        self.out.mkdir()

    def script(self, body):
        path = self.root / 'tool'
        path.write_text('#!%s\n%s' % (sys.executable, body))
        path.chmod(0o755)
        return str(path)


class UProf(Folder):
    def watch(self, code=0, times=((10.0, 20.0), (14.0, 26.0))):
        tool = self.script(UPROF.replace('REPORT', repr(REPORT)).replace('EXIT', str(code)))
        self.over = []
        # The clock says that collecting took twice as long as it was told.
        with mock.patch.object(uprof, 'windows_path', str), \
                mock.patch.object(uprof, 'processor_time', mock.Mock(side_effect=times)), \
                mock.patch.object(uprof.time, 'monotonic', mock.Mock(side_effect=[100, 104])):
            with mock.patch.object(uprof.support, 'execute', self.execute):
                return uprof.watch(tool, 12, 'shop.exe', 2, self.out, self.root / 'stage',
                                   lambda: self.over.append(1))

    @staticmethod
    def execute(argv, directory, stem, timeout, env, cwd):
        done = subprocess.run(argv, cwd=cwd, env=env, capture_output=True, text=True, check=False,
                              timeout=timeout)
        return {'returncode': done.returncode, 'said': done.stderr}

    def test_the_seconds_are_windows_own_and_the_shares_are_uprofs(self):
        about, functions = self.watch()
        self.assertEqual(about, {'seconds': 5.0, 'seconds that uProf saw': 1.0})
        self.assertEqual([(name, round(seconds, 6)) for name, seconds, _ in functions], [
            ('[the kernel]', 3.0), ('field<fixed_string<2>{"id"}> ask(int,char)', 1.0),
            ('[no name in ntdll.dll]', 0.6), ('send(void)', 0.4)])
        self.assertEqual(self.over, [1])

    def test_the_report_and_the_session_stay_and_the_stage_goes(self):
        self.watch()
        self.assertEqual((self.out / 'report.csv').read_text(), REPORT)
        self.assertTrue((self.out / 'session/raw.prd').exists())
        self.assertEqual(list((self.root / 'stage').iterdir()), [])

    def test_a_failure_of_uprof_is_told_and_leaves_no_stage(self):
        with self.assertRaisesRegex(ValueError, 'collection exited 5'):
            self.watch(code=5)
        self.assertEqual(list((self.root / 'stage').iterdir()), [])


class VTune(Folder):
    def test_a_running_program_is_watched_for_so_long(self):
        over = []
        about, functions = vtune.watch(self.script(VTUNE), 12, 'shop', 2, self.out,
                                       lambda: over.append(sorted(os.listdir(self.out))))
        self.assertEqual(about['seconds'], 1.5)
        self.assertEqual(functions, [('ask', 1.0, 'shop'), ('send', 0.5, 'libc')])
        # Told once, after the collection and before the reports.
        self.assertEqual(over, [['collection.stderr', 'collection.stdout', 'result']])

    def test_a_failure_of_vtune_is_told(self):
        with self.assertRaisesRegex(ValueError, 'collection exited 1'):
            vtune.watch(self.script('raise SystemExit(1)'), 12, 'shop', 2, self.out)


def sample(address):
    return struct.pack('=IHHQII', sampling.SAMPLE, 0, 24, address, 1, 1)


class Samples(unittest.TestCase):
    def test_a_ring_has_samples_and_says_what_it_lost(self):
        lost = struct.pack('=IHHQQ', sampling.LOST, 0, 24, 7, 5)
        other = struct.pack('=IHHQ', 14, 0, 16, 99)
        self.assertEqual(sampling.parsed(sample(1) + lost + other + sample(2)), ([1, 2], 5))

    def test_an_address_gets_the_function_that_holds_it_and_no_neighbor(self):
        file = sampling.Mapped.__new__(sampling.Mapped)
        file.parts = [(0x1000, 0x5000, 0x100)]
        file.starts, file.names = [0x5010, 0x5080], [(0x10, 'first'), (0, 'last')]
        self.assertEqual([file.function(at) for at in (
            0x100f, 0x1010, 0x101f, 0x1020, 0x1080, 0x10ff, 0x1100, 0xfff)],
            ['', 'first', 'first', '', 'last', 'last', '', ''])

    def test_what_a_runtime_compiled_has_the_names_that_it_wrote(self):
        areas = [(0x100, 0x200, 0, ''), (0x300, 0x400, 0, '[vdso]')]
        found = sampling.named({0x110: 2, 0x11f: 1, 0x120: 4, 0x310: 8, 0x900: 16}, areas,
                               [(0x110, 0x120, 'Shop.Ask')])
        self.assertEqual(found, {('Shop.Ask', 'compiled while it ran'): 3,
                                 ('[no name in no file]', 'no file'): 20,
                                 ('[no name in [vdso]]', '[vdso]'): 8})

    def test_a_program_that_runs_is_seen_in_the_function_where_it_is(self):
        # Two threads, one of which begins while it is watched, in a function that libc names.
        code = ('import ctypes, threading, time\n'
                'sort = ctypes.CDLL(None).qsort\n'
                'order = ctypes.cast(ctypes.CDLL(None).strcmp, ctypes.c_void_p)\n'
                'def work():\n'
                '  data = ctypes.create_string_buffer(b"ab" * 200000)\n'
                '  while True: sort(data, 200000, 2, order)\n'
                'threading.Thread(target=work, daemon=True).start()\n'
                'print(flush=True)\n'
                'time.sleep(0.5)\nwork()\n')
        program = subprocess.Popen([sys.executable, '-c', code], stdout=subprocess.PIPE)
        self.addCleanup(program.stdout.close)
        self.addCleanup(program.wait)
        self.addCleanup(program.kill)
        program.stdout.readline()
        began, over = time.monotonic(), []
        about, functions = sampling.watch(program.pid, 1.5,
                                          lambda: over.append(time.monotonic() - began))
        self.assertGreaterEqual(over[0], 1.5)
        self.assertEqual(about['lost'], 0)
        self.assertGreater(about['samples'], 100)
        # One for each millisecond of processor time, and none twice.
        self.assertLess(about['samples'], 1300 * about['seconds'])
        whole = sum(seconds for _, seconds, _ in functions)
        self.assertAlmostEqual(whole, about['seconds'], places=6)
        in_libc = sum(seconds for _, seconds, name in functions if name.startswith('libc'))
        self.assertGreater(in_libc, whole / 2)
        self.assertEqual(len(functions), len({each[0:3:2] for each in functions}))
        self.assertEqual([s for _, s, _ in functions], sorted(
            (s for _, s, _ in functions), reverse=True))

    def test_the_kernels_part_is_one_line_by_the_times_that_it_keeps(self):
        with mock.patch.object(sampling, 'computed', mock.Mock(side_effect=[(1, 2), (3, 7)])), \
                mock.patch.object(sampling, 'look_for', lambda *_: ({0x110: 3, 0x900: 1}, 0)), \
                mock.patch.object(sampling, 'maps_of', lambda _: []), \
                mock.patch.object(sampling, 'written_names', lambda _: [(0x110, 0x120, 'Ask')]):
            about, functions = sampling.watch(1, 1)
        self.assertEqual(about['seconds'], 7)
        self.assertEqual([each[:2] for each in functions], [
            ('[the kernel]', 5), ('Ask', 1.5), ('[no name in no file]', 0.5)])

    def test_a_program_that_only_waits_is_said_to_have_done_nothing(self):
        program = subprocess.Popen(['sleep', '60'])
        self.addCleanup(program.wait)
        self.addCleanup(program.kill)
        end = time.monotonic() + 30
        while '(sleep) S' not in Path('/proc/%d/stat' % program.pid).read_text():
            self.assertLess(time.monotonic(), end, 'it never began to sleep')
            time.sleep(0.01)
        with self.assertRaisesRegex(sampling.CannotWatch, 'did not compute'):
            sampling.watch(program.pid, 0.2)

    def test_a_program_that_ended_is_said_to_have_ended(self):
        program = subprocess.Popen(['true'])
        program.wait()
        with self.assertRaisesRegex(sampling.CannotWatch, 'ended'):
            sampling.look_for(program.pid, 0.2)

    def test_threads_that_begin_later_are_watched_too(self):
        class Thread:
            def __init__(self, tid):
                self.tid = tid

            def take(self):
                return [self.tid], 0

            def close(self):
                pass
        seen = [{1}, {1, 2}]
        with mock.patch.object(sampling, 'Thread', Thread), mock.patch.object(
                sampling, 'threads_of', lambda pid: seen.pop(0) if len(seen) > 1 else seen[0]):
            counts, _ = sampling.look_for(0, 0.5)
        self.assertGreater(counts[1], counts[2])
        self.assertGreater(counts[2], 0)


if __name__ == '__main__':
    unittest.main()
