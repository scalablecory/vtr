"""tools/mutate/changed.py: which files that changed during a run an oracle of it reads.
Mutations: tools/tests/mutate_mutations.json."""
from pathlib import Path
import subprocess
import sys
import tempfile
import types
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from mutate import changed  # noqa: E402

FILES = {'tools/a.py': 'import b\n', 'tools/b.py': '', 'tools/c.py': '',
         'tools/tests/test_a.py': 'import a\n', 'lib/x.cpp': '', 'lib/CMakeLists.txt': ''}


class ReadBy(unittest.TestCase):
    def setUp(self):
        self.root = self.enterContext(tempfile.TemporaryDirectory())
        for path, text in FILES.items():
            Path(self.root, path).parent.mkdir(parents=True, exist_ok=True)
            Path(self.root, path).write_text(text)
        for words in (['init', '-q'], ['add', '-A'], ['-c', 'user.name=t', '-c', 'user.email=t@t',
                                                      'commit', '-q', '-m', 'all']):
            subprocess.run(['git', *words], cwd=self.root, check=True)

    def read(self, entries, paths=(*FILES, 'gone.txt'), **kw):
        return sorted(changed.read_by(entries, paths, self.root, 'linux-gcc', **kw))

    def test_a_command_reads_what_it_names_and_what_that_imports(self):
        Path(self.root, 'lib/new.txt').write_text('')  # not committed, and named
        self.assertEqual(
            self.read([{'cmd': 'python3 -m unittest -q tools/tests/test_a.py lib/new.txt'}],
                      (*FILES, 'gone.txt', 'lib/new.txt')),
            ['gone.txt', 'lib/new.txt', 'tools/a.py', 'tools/b.py', 'tools/tests/test_a.py'])

    def state(self, **tests):
        """A record in which each test of `tests` has these inputs."""
        self.asked = []

        def of(preset):
            self.asked.append(preset)
            return types.SimpleNamespace(inputs=lambda name: tests.get(name))
        return lambda root: types.SimpleNamespace(
            files=set(FILES), of=of, cmd_inputs=lambda cmd: {'tools/c.py'})

    def test_a_test_reads_what_it_is_built_from_and_any_cmake_file(self):
        state = self.state(x_test=({'lib/x.cpp'}, '', False), y_test=({'tools/b.py'}, '', False),
                           coarse_test=(set(), '', True))
        self.assertEqual(self.read([{'test': 'x_test,y_test', 'preset': 'p'}], FILES, state=state),
                         ['lib/CMakeLists.txt', 'lib/x.cpp', 'tools/b.py'])
        self.assertEqual(self.asked, ['p', 'p'])
        self.assertEqual(self.read([{'cmd': 'python3 tools/check.py test x_test'}], FILES,
                                   state=state), ['lib/CMakeLists.txt', 'lib/x.cpp', 'tools/c.py'])
        self.assertEqual(self.asked, ['p', 'p', 'linux-gcc'])

    def test_what_cannot_be_told_counts_as_read(self):
        state = self.state(coarse_test=(set(), '', True))
        for name in ('coarse_test', 'unknown_test'):
            self.assertEqual(self.read([{'test': name}], FILES, state=state), sorted(FILES))

        def fails(_):
            raise OSError('no record of runs')
        self.assertEqual(self.read([{'cmd': 'true'}], FILES, state=fails), sorted(FILES))


if __name__ == '__main__':
    unittest.main()
