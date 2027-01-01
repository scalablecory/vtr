"""tools/perf/kernel_side.py and tools/perf/calls.py: what the system counts of a program, and its
time by system call. No event of a system call is opened here, since their numbers are not for
everybody: page faults stand in for them, of which the kernel tells a begin and an end too.
Mutations: tools/tests/perf_calls_mutations.json."""
import ctypes
import itertools
import json
import mmap
import os
from pathlib import Path
import select
import struct
import subprocess
import sys
import tempfile
import time
import types
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'perf'))
import calls  # noqa: E402
import kernel_side  # noqa: E402
import sampling  # noqa: E402

ENTER, EXIT = calls.ENTER, calls.EXIT
FAULT_BEGINS, FAULT_ENDS = 2, 5  # of the software events: all page faults, and those without a disk


def ring_of_nothings(count):
    """A ring whose kernel side has taken and completed `count` operations that do nothing."""
    call = ctypes.CDLL(None, use_errno=True).syscall
    call.restype = ctypes.c_long
    about = bytearray(120)
    struct.pack_into('=I', about, 8, 1 << 16)  # no array beside the entries
    file = call(425, 8, (ctypes.c_char * 120).from_buffer(about))
    if file < 0:
        raise unittest.SkipTest('no io_uring here')
    tail, = struct.unpack_from('=I', about, 40 + 4)
    with mmap.mmap(file, mmap.PAGESIZE) as ring, mmap.mmap(
            file, 8 * 64, offset=0x10000000) as entries:
        entries[:] = bytes(8 * 64)
        struct.pack_into('=I', ring, tail, count)
        if call(426, file, count, 0, 0, 0, 0) != count:
            raise unittest.SkipTest('this kernel has other rings')
    return file


class Counted(unittest.TestCase):
    def test_a_ring_says_how_many_operations_it_had(self):
        idle = ring_of_nothings(0)
        self.addCleanup(os.close, idle)
        then = kernel_side.now(os.getpid())
        file = ring_of_nothings(3)
        self.addCleanup(os.close, file)
        took = kernel_side.between(then, kernel_side.now(os.getpid()))
        self.assertEqual([took[name] for name in ('rings', 'operations', 'completions')], [2, 3, 3])

    def test_a_threads_sleeps_and_the_page_faults_are_counted(self):
        then = kernel_side.now(os.getpid())
        for _ in range(20):
            time.sleep(0.001)
        with mmap.mmap(-1, 50 * mmap.PAGESIZE, mmap.MAP_PRIVATE | mmap.MAP_ANONYMOUS) as pages:
            pages.madvise(mmap.MADV_NOHUGEPAGE)
            for place in range(0, len(pages), mmap.PAGESIZE):
                pages[place] = 1
        took = kernel_side.between(then, kernel_side.now(os.getpid()))
        self.assertGreaterEqual(took['sleeps'], 20)
        self.assertGreaterEqual(took['page faults'], 50)
        self.assertGreaterEqual(took['seconds'], 0.02)

    def test_a_number_that_began_again_a_new_thread_and_one_that_ended_are_reckoned_right(self):
        then = {'at': 1, 'kernel': 1, 'own code': 1, 'page faults': 0, 'rings': {4: (2**32 - 1, 7)},
                'threads': {1: {'sleeps': 5, 'put aside': 1}, 2: {'sleeps': 9, 'put aside': 9}}}
        later = {'at': 3, 'kernel': 2, 'own code': 1.5, 'page faults': 4,
                 'rings': {4: (2, 7), 5: (10, 20)},
                 'threads': {1: {'sleeps': 8, 'put aside': 1}, 3: {'sleeps': 2, 'put aside': 4}}}
        self.assertEqual(kernel_side.between(then, later), {
            'seconds': 2, 'kernel': 1, 'own code': 0.5, 'page faults': 4, 'sleeps': 5,
            'put aside': 4, 'threads that ended': 1, 'rings': 2, 'rings that told nothing': 0,
            'operations': 13, 'completions': 20})
        # One that told nothing at the begin would have all that it ever did in these seconds.
        for side in then, later:
            took = kernel_side.between(*({**its, 'rings': {**its['rings'], 4: None}}
                                         if its is side else its for its in (then, later)))
            self.assertNotIn('operations', took)
            self.assertEqual(kernel_side.lines(took, 1)[-1], 'io_uring: not counted, since the '
                             'kernel told nothing of 1 of its rings')

    def test_a_ring_that_the_kernel_works_on_is_asked_again(self):
        with tempfile.TemporaryDirectory() as folder:
            path = os.path.join(folder, '3')

            def busy(until):
                Path(path).write_text('pos:\t0\n', encoding='utf-8')
                waits = []

                def sleep(seconds):
                    waits.append(seconds)
                    if len(waits) == until:
                        Path(path).write_text('SqHead:\t7\nSqTail:\t9\nCqTail:\t5\n',
                                              encoding='utf-8')
                with mock.patch.object(kernel_side.time, 'sleep', sleep):
                    return kernel_side.ring_of(path), len(waits)
            self.assertEqual(busy(3), ((7, 5), 3))
            self.assertEqual(busy(None), (None, kernel_side.ASKED))

    def test_windows_tells_reads_and_writes_and_the_page_what_it_does_not(self):
        def said(reads):
            return types.SimpleNamespace(stdout=json.dumps({
                'KernelModeTime': reads * 10**7, 'UserModeTime': 0, 'PageFaults': 0,
                **dict.fromkeys(kernel_side.WINDOWS, 0), 'ReadOperationCount': reads}))
        with mock.patch.object(kernel_side.subprocess, 'run', side_effect=[
                said(1), said(3), types.SimpleNamespace(stdout='')]) as run:
            took = kernel_side.between(kernel_side.of_windows(77), kernel_side.of_windows(77))
            self.assertIn('ProcessId=77', run.call_args.args[0][-1])
            with self.assertRaisesRegex(ValueError, 'no program 77 runs'):
                kernel_side.of_windows(77)
        self.assertEqual((took['reads'], took['kernel'], took['writes']), (2, 2, 0))
        took['seconds'] = 2
        lines = kernel_side.lines(took, 4)
        self.assertIn('for a request: 0.25 reads, 0 writes', lines[1])
        self.assertIn('is not divided', lines[2])

    def test_all_is_told_for_a_request(self):
        took = {'seconds': 10, 'own code': 1, 'kernel': 3, 'sleeps': 500, 'put aside': 20,
                'page faults': 1, 'threads that ended': 0, 'rings': 1, 'operations': 3000,
                'completions': 2000, 'rings that told nothing': 0}
        self.assertEqual(kernel_side.lines(took, 100), [
            '4.000 ms of processor time for a request, 75 % of it in the kernel',
            'for a request: a thread slept 0.5 times and was put aside for others 0.02 times, '
            '0.001 page faults',
            'io_uring: 3 operations and 2 completions for a request, 6 operations for each sleep; '
            'which ones, only the server knows'])
        lines = kernel_side.lines({**took, 'rings': 0, 'threads that ended': 2}, 100)
        self.assertEqual(lines[2:], [
            '2 threads ended meanwhile, and their sleeps are not counted'])
        self.assertIn('no operations for each sleep',
                      kernel_side.lines({**took, 'sleeps': 0}, 100)[2])
        for nothing in (kernel_side.lines(took, 0),
                        kernel_side.lines({**took, 'kernel': 0, 'own code': 0}, 100)):
            self.assertEqual(len(nothing), 1)
            self.assertIn('nothing is said', nothing[0])
        self.assertEqual([kernel_side.each(*two) for two in ((999.4, 1), (999.6, 1), (12345, 1))],
                         ['999', '1,000', '12,345'])


class Numbers(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.events, self.file = Path(temp.name, 'events'), Path(temp.name, 'written')

    def numbers(self):
        return calls.numbers(str(self.events), str(self.file))

    def refusal(self):
        with self.assertRaises(calls.CannotName) as why:
            self.numbers()
        self.assertIn('sudo', str(why.exception))  # each says what to do
        return str(why.exception)

    def write(self, *lines, kernel=None):
        its = os.uname()
        self.file.write_text('\n'.join([kernel or its.release + ' ' + its.version, *lines]) + '\n')

    def test_they_are_read_where_the_kernel_says_them(self):
        for name, number in (('sys_enter_read', 7), ('sys_exit_read', 6)):
            (self.events / name).mkdir(parents=True)
            (self.events / name / 'id').write_text('%d\n' % number)
        (self.events / 'enable').write_text('0')
        self.write('/x/sys_enter_read/id:1', '/x/sys_exit_read/id:2')
        names = ['enable', 'sys_enter_read', 'filter', 'sys_exit_read']
        with mock.patch.object(calls.os, 'listdir', lambda _: names):
            self.assertEqual(self.numbers(), {(ENTER, 'read'): 7, (EXIT, 'read'): 6})

    def test_they_are_read_from_what_somebody_wrote_down_for_this_kernel(self):
        self.write('/x/sys_enter_read/id:1', '/x/sys_exit_read/id:2', 'grep: something')
        self.assertEqual(self.numbers(), {(ENTER, 'read'): 1, (EXIT, 'read'): 2})
        self.write('/x/sys_enter_read/id:1', '/x/sys_exit_read/id:2', kernel='6.1 another')
        self.assertIn('of another kernel', self.refusal())
        self.write('/x/sys_enter_read/id:1')
        self.assertIn('no number of a call', self.refusal())
        self.file.write_text('')
        self.assertIn('of another kernel', self.refusal())

    def test_without_them_nobody_guesses(self):
        with mock.patch.object(sampling, 'opened', side_effect=AssertionError):
            self.assertIn('not for everybody', self.refusal())


def record(kind, *fields, bits=0):
    return struct.pack('=IHH%dQ' % len(fields), kind, bits, 8 + 8 * len(fields), *fields)


def switch(when, out):
    return record(calls.SWITCH, when, 99, bits=calls.SWITCHED_OUT if out else 0)


class Spent(unittest.TestCase):
    NAMES = {1: (ENTER, 'read'), 2: (EXIT, 'read'), 3: (ENTER, 'futex'), 4: (EXIT, 'futex')}

    def spent(self, *records):
        into = {'read': [0, 0, 0], 'futex': [0, 0, 0]}
        return calls.spent(b''.join(records), self.NAMES, into), into

    def begin(self, when, its=1):
        return record(sampling.SAMPLE, its, when)

    def test_a_call_that_waits_computed_for_the_rest_of_its_time(self):
        lost, into = self.spent(
            self.begin(100), switch(150, True), switch(200, False), self.begin(230, 2),
            switch(300, True), switch(900, False),  # between two calls: nobody's
            self.begin(1000), self.begin(1010, 2), self.begin(2000, 3), self.begin(2001, 4))
        self.assertEqual((lost, into), (0, {'read': [2, 90, 50], 'futex': [1, 1, 0]}))

    def test_what_began_before_or_lost_its_end_is_no_call(self):
        lost, into = self.spent(
            switch(5, False), self.begin(10, 2), self.begin(100), record(sampling.LOST, 1, 7),
            self.begin(500, 2), self.begin(600), self.begin(610, 2))
        self.assertEqual((lost, into['read']), (7, [1, 10, 0]))
        # Of a call that never comes back (exit), the next one is not the end.
        self.assertEqual(self.spent(self.begin(1), self.begin(5, 4))[1]['futex'], [0, 0, 0])


TOUCHES = '''
import mmap, time
end = time.monotonic() + 20
print('on', flush=True)
while time.monotonic() < end:
    with mmap.mmap(-1, 64 * 4096, mmap.MAP_PRIVATE | mmap.MAP_ANONYMOUS) as pages:
        pages.madvise(mmap.MADV_NOHUGEPAGE)
        for place in range(0, len(pages), 4096):
            pages[place] = 1
    time.sleep(0.005)
'''


class Live(unittest.TestCase):
    def test_begins_and_ends_come_through_the_kernels_rings_with_their_times(self):
        program = subprocess.Popen([sys.executable, '-c', TOUCHES], stdout=subprocess.PIPE)
        self.addCleanup(program.stdout.close)
        self.addCleanup(program.wait)
        self.addCleanup(program.kill)
        program.stdout.readline()
        known = {(ENTER, 'read'): FAULT_BEGINS, (EXIT, 'read'): FAULT_ENDS}
        with mock.patch.object(calls, 'TRACEPOINT', sampling.SOFTWARE):
            took, counts = calls.during(program.pid, 0.5, [program.pid], ['read'], known,
                                        calls.Counted)
            self.assertGreater(took['page faults'], 64)
            self.assertAlmostEqual(counts[0]['read'] / took['page faults'], 1, delta=0.2)
            took, [(data, names)] = calls.during(program.pid, 0.5, [program.pid], ['read'], known,
                                                 calls.Timed)
        into = {'read': [0, 0, 0]}
        self.assertEqual(calls.spent(data, names, into), 0)
        number, computed, _ = into['read']
        self.assertAlmostEqual(number / took['page faults'], 1, delta=0.2)
        self.assertTrue(50 * number < computed < 1e9 * took['seconds'], into)

    def test_no_record_wakes_a_reader_up(self):
        """Each wake-up is an interrupt: it made the calls of a small program six times as dear."""
        ring = sampling.Ring(sampling.opened(sampling.SOFTWARE, FAULT_BEGINS, 0, 1, calls.TIME), 64)
        try:
            with mmap.mmap(-1, 8 * mmap.PAGESIZE) as pages:
                for at in range(0, len(pages), mmap.PAGESIZE):
                    pages[at] = 1
            waiting = select.poll()
            waiting.register(ring.file, select.POLLIN)
            self.assertEqual(waiting.poll(0), [])
            self.assertGreaterEqual(len(ring.raw()), 8 * 16)
        finally:
            ring.close()

    def test_a_program_that_ended_is_said_to_have_ended(self):
        program = subprocess.Popen(['true'])
        program.wait()
        with self.assertRaises((sampling.CannotWatch, FileNotFoundError)):
            calls.during(program.pid, 0.1, [program.pid], ['read'], {(ENTER, 'read'): 2},
                         calls.Counted)


def took(seconds, kernel, own=0.1, operations=0):
    return {'seconds': seconds, 'kernel': kernel * seconds, 'own code': own * seconds,
            'operations': operations}


class Watch(unittest.TestCase):
    def watch(self, threads, per_second=lambda kind: 10):
        """Its answer, and what it opened: (what, threads, kinds, seconds)."""
        opened, over = [], []
        before = dict.fromkeys(threads, 0)

        def during(_, seconds, those, kinds, known, what):
            self.assertEqual(over, [])
            opened.append((what, those, kinds, seconds))
            if what is calls.Counted:
                return took(2, 0.3), [{kind: 2 * per_second(kind) for kind in kinds}
                                      for _ in those]
            names = {number: name for name, number in known.items()}
            return took(2, 0.4), [(b''.join(
                record(sampling.SAMPLE, known[side, kind], when) for kind in kinds
                for side, when in ((ENTER, 0), (EXIT, 10**8))), names) for _ in those]
        known = {(side, kind): number for number, (side, kind) in enumerate(
            (side, kind) for kind in calls.KINDS[:-1] for side in (ENTER, EXIT))}
        looks = mock.Mock(side_effect=[before, threads])
        plain = [took(1, 0.2), took(1, 0.26), *[took(1, 0.18)] * (calls.PIECES - 2)]
        with mock.patch.object(calls, 'kernel_times', looks), \
                mock.patch.object(calls, 'PLAIN', 0), \
                mock.patch.object(calls, 'during', during), \
                mock.patch.object(kernel_side, 'now', mock.Mock(side_effect=itertools.count())), \
                mock.patch.object(kernel_side, 'between', lambda then, later: (
                    self.assertEqual(later, then + 1), plain.pop(0))[1]):
            found = calls.watch(1, 10, known, lambda: over.append(1))
        self.assertEqual(over, [1])
        return found, opened

    def test_never_more_than_the_most_events_are_open_and_every_kind_is_counted(self):
        for many in (1, 4, 16, 40):
            found, opened = self.watch(dict.fromkeys(range(many), 1.0))
            counted = [each for each in opened if each[0] is calls.Counted]
            timed = [each for each in opened if each[0] is calls.Timed]
            self.assertEqual([kind for each in counted for kind in each[2]],
                             list(calls.KINDS[:-1]))
            self.assertEqual(sum(len(each[2]) for each in timed), calls.MATTER)
            for _, those, kinds, _ in counted:
                self.assertLessEqual(len(those) * len(kinds), calls.MOST_EVENTS)
            for _, those, kinds, seconds in timed:
                self.assertLessEqual(len(those) * (1 + 2 * len(kinds)), calls.MOST_EVENTS)
                self.assertGreaterEqual(seconds, 1)
            self.assertEqual(found['threads'], min(many, calls.MOST_THREADS))
            self.assertEqual(found['rounds'], len(opened))
            self.assertEqual(found['without a number'], [calls.KINDS[-1]])

    def test_the_most_frequent_calls_get_their_times_for_a_second(self):
        found, _ = self.watch({1: 1.0}, lambda kind: {'futex': 50, 'read': 20}.get(kind, 0))
        self.assertEqual(found['times a second'], {
            kind: {'calls': 0.5, 'computed': 0.05, 'waited': 0} for kind in ('futex', 'read')})
        self.assertEqual(found['calls a second']['futex'], 50)
        self.assertAlmostEqual(calls.cost(found, 'timing'), 0.5 / 0.3 - 1)
        self.assertEqual([round(each, 9) for each in found['each second before']],
                         [0.3, 0.36, 0.28, 0.28, 0.28])

    def test_the_threads_with_the_kernels_time_are_watched_the_busiest_first(self):
        self.assertEqual(calls.busiest({1: 5}, {1: 5, 2: 1, 3: 3}), ([3, 2], 1))
        self.assertEqual(calls.busiest({}, {1: 100, 2: 1, 3: 0.1}), ([1, 2], 101 / 101.1))
        self.assertEqual(calls.busiest({}, {1: 0, 2: 0}), ([1], 1))

    def test_it_ends_within_the_time_that_it_said(self):
        for many in (1, 3, 5, 9, 16):
            _, opened = self.watch(dict.fromkeys(range(many), 1.0))
            events = sum((1 if what is calls.Counted else 2) * len(kinds)
                         for what, _, kinds, _ in opened)
            self.assertLessEqual(calls.PLAIN + sum(each[3] for each in opened)
                                 + events * calls.CLOSING, calls.seconds_for(10))


class Page(unittest.TestCase):
    FOUND = {'plain': took(5, 0.3, operations=10_000), 'counting': took(1, 0.31),
             'timing': took(10, 0.35), 'threads': 2, "part of the kernel's time": 0.97, 'lost': 0,
             'calls a second': {'io_uring_enter': 1000, 'futex': 500, 'close': 10, 'read': 0},
             'times a second': {'futex': {'calls': 500, 'computed': 0.04, 'waited': 1},
                                'io_uring_enter': {'calls': 1000, 'computed': 0.2, 'waited': 0}},
             'rounds': 2, 'without a number': [], 'each second before': [0.38, 0.4, 0.42]}

    def lines(self, held=True, **more):
        return calls.lines({**self.FOUND, **more}, 1000, held)

    def test_each_call_has_its_share_its_number_and_its_time(self):
        lines = self.lines()
        self.assertIn('the kernel had 77.8 % of the processor time (75.0 % before', lines[1])
        self.assertEqual([line.split() for line in lines[4:6]], [
            ['44.4', '%', '1', '200.00', '0.0', 'io_uring_enter'],
            ['8.9', '%', '0.5', '80.00', '2000.0', 'futex']])
        self.assertTrue(lines[6].startswith('  24.4 %') and 'in no call above' in lines[6])
        self.assertIn('counted alone, for a request: close 0.01', lines)
        self.assertIn('io_uring: 2 operations for each io_uring_enter', lines)
        self.assertIn('2 threads were watched, with 97 % of the time in the kernel', lines)
        self.assertIn('about 0.05 us for each of its calls', lines[-1])

    def test_what_the_watching_cost_is_told_when_the_load_was_the_same(self):
        text = '\n'.join(self.lines())
        self.assertIn('+2 % of processor time while it counted, and +12 % while it took', text)
        self.assertIn('\nwithout it, one second differed from another by up to 10 %', text)
        self.assertIn('that is much', text)
        self.assertNotIn('that is much', '\n'.join(self.lines(timing=took(10, 0.33))))
        self.assertIn('not known without a rate', '\n'.join(self.lines(held=False)))
        self.assertNotIn('that is much', '\n'.join(self.lines(held=False)))

    def test_what_makes_it_less_sure_is_told(self):
        text = '\n'.join(self.lines())
        for more, said in (({'lost': 5}, '5 records were lost'), ({'rounds': 7}, 'in 7 rounds'),
                           ({'without a number': ['ppoll']}, 'has no number of ppoll'),
                           ({'timing': took(5, 0.2)}, 'THE CALLS ARE MORE')):
            self.assertNotIn(said, text)
            self.assertIn(said, '\n'.join(self.lines(**more)))
        self.assertEqual(len(self.lines(plain=took(5, 0, 0))), 1)
        nothing = {'seconds': 0, 'kernel': 0, 'own code': 0, 'operations': 0}
        self.assertEqual(self.lines(timing=nothing), ['it made no system call that is known here'])


if __name__ == '__main__':
    unittest.main()
