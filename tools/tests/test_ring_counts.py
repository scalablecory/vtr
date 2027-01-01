"""tools/perf/ring_counts.py, over files as `shop_counted` writes them, and against the C++ that it
has to agree with. Mutations: tools/tests/suite_trace_mutations.json."""
from pathlib import Path
import re
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools/perf'))
import ring_counts  # noqa: E402


class Counts(unittest.TestCase):
    def told(self, *threads):
        """now() of a file in which each thread has these numbers: {place in its row: count}."""
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        raw = bytearray(ring_counts.THREADS * ring_counts.PLACE)
        for at, counts in threads:
            for place, count in counts.items():
                start = at * ring_counts.PLACE + 8 * place
                raw[start:start + 8] = count.to_bytes(8, sys.byteorder)
        path = Path(temp.name, 'counts')
        path.write_bytes(raw)
        return ring_counts.now(path)

    def test_all_threads_count_and_only_what_came_in_between(self):
        # poll's calls, sleep's calls, poll's operations, 27 receives, 26 sends, one unknown
        then = self.told((0, {1: 5, 4: 1, 8: 9, 14 + 27: 9}))
        later = self.told((0, {1: 105, 4: 51, 8: 209, 14 + 27: 159}),
                          (255, {1: 100, 4: 50, 8: 200, 14 + 26: 249, 14 + 127: 1}))
        took = ring_counts.between(then, later)
        self.assertEqual({why: n for why, n in took['enters'].items() if n},
                         {'poll': 200, 'sleep': 100})
        self.assertEqual({why: n for why, n in took['submitted'].items() if n}, {'poll': 400})
        self.assertEqual(took['operations'], {'send': 249, 'receive': 150, 'operation 127': 1})
        self.assertEqual(ring_counts.lines(took, 100), [
            'its rings, for a request: 3 calls of io_uring_enter, with 4 operations',
            '   calls  operations  in each  why it was called',
            "       2           4     2.00  the loop's pass",
            '       1           0     0.00  a sleep',
            'the operations: 2.49 send, 1.5 receive, 0.01 operation 127'])

    def test_nothing_is_said_for_a_request_when_there_was_none(self):
        none = ring_counts.between(self.told(), self.told())
        some = ring_counts.between(self.told(), self.told((0, {1: 5})))
        for took, requests in ((none, 7), (some, 0)):
            self.assertEqual(ring_counts.lines(took, requests),
                             ['its rings were not used, or nothing was answered'])

    def test_another_file_is_refused(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder, 'counts')
            path.write_bytes(bytes(ring_counts.PLACE))
            with self.assertRaisesRegex(ValueError, 'has 1152 bytes and not the 294912'):
                ring_counts.now(path)

    def test_it_agrees_with_the_program(self):
        header = (ROOT / 'hal/linux/uring/include/vtr/uring/ring_counts.hpp').read_text()
        reasons = re.search(r'enum class enter_reason[^{]*\{(.*?)\};', header, re.S)[1]
        self.assertEqual(re.findall(r'^\s*(\w+),', reasons, re.M), list(ring_counts.REASONS))
        self.assertIn('counted_opcodes = %d;' % ring_counts.OPCODES, header)
        shared = (ROOT / 'benchmarks/suite/servers/vtr/counted_ring.cpp').read_text()
        self.assertIn('threads = %d;' % ring_counts.THREADS, shared)
        self.assertIn('sizeof(place) == %d)' % ring_counts.PLACE, shared)
        self.assertIn('getenv("%s")' % ring_counts.VARIABLE, shared)


if __name__ == '__main__':
    unittest.main()
