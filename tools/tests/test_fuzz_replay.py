"""tools/testing/src/fuzz_replay.cpp, the corpus replay every `<x>_fuzz_replay` test runs:
built here with g++-14 against a stub fuzz entry that logs each input's size, and run on
fixture corpora. Mutations: tools/tests/fuzz_replay_mutations.json."""
from pathlib import Path
import subprocess
import tempfile
import unittest

SOURCE = Path(__file__).resolve().parents[1] / 'testing' / 'src' / 'fuzz_replay.cpp'
STUB = r'''
#include <cstddef>
#include <cstdint>
#include <cstdio>
extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t*, std::size_t size) {
  std::printf("input %zu\n", size);
  return 0;
}
'''
EDGES = len(range(0, 257, 7))  # the replay's edge inputs: lengths 0, 7, ..., 252


class Replay(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.dir = tempfile.TemporaryDirectory()
        stub = Path(cls.dir.name, 'stub.cpp')
        stub.write_text(STUB)
        cls.exe = str(Path(cls.dir.name, 'replay'))
        subprocess.run(['/usr/bin/g++-14', '-std=c++23', '-O0', str(SOURCE), str(stub), '-o',
                        cls.exe], check=True)

    @classmethod
    def tearDownClass(cls):
        cls.dir.cleanup()

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)

    def corpus(self, name, files):
        d = Path(self.tmp.name, name)
        d.mkdir()
        for i, data in enumerate(files):
            sub = d / ('nested' if i % 2 else '')
            sub.mkdir(exist_ok=True)
            (sub / ('seed%d' % i)).write_bytes(data)
        return str(d)

    def run_replay(self, *paths):
        return subprocess.run([self.exe, *paths], capture_output=True, text=True, timeout=60)

    def test_corpus_files_and_edge_inputs_are_counted_apart(self):
        corpus = self.corpus('corpus', [b'abc', b'', b'12345'])
        single = Path(self.tmp.name, 'one')
        single.write_bytes(b'xy')
        p = self.run_replay(corpus, str(single))
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertEqual(p.stderr, 'replayed 4 corpus files and %d edge inputs\n' % EDGES)
        sizes = [int(l.split()[1]) for l in p.stdout.splitlines()]
        self.assertEqual(sorted(sizes[:4]), [0, 2, 3, 5])  # every file, whole
        self.assertEqual(sizes[4:], list(range(0, 257, 7)))

    def test_no_path_runs_the_edge_inputs_alone(self):
        p = self.run_replay()
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertEqual(p.stderr, 'replayed 0 corpus files and %d edge inputs\n' % EDGES)

    def test_a_directory_with_no_file_fails(self):
        empty = self.corpus('empty', [])
        Path(empty, 'sub').mkdir()
        p = self.run_replay(self.corpus('full', [b'a']), empty)
        self.assertEqual(p.returncode, 1)
        self.assertIn('holds no file', p.stderr)
        self.assertNotIn('replayed', p.stderr)

    def test_a_path_that_does_not_exist_fails(self):
        p = self.run_replay(str(Path(self.tmp.name, 'no-such-corpus')))
        self.assertEqual(p.returncode, 1)
        self.assertIn('does not exist', p.stderr)
        self.assertEqual(p.stdout, '')  # nothing ran


if __name__ == '__main__':
    unittest.main()
