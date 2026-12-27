"""`frames.py try` (tools/frames/try_copy.py), on the build tree of linked_tree.py, whose compiler
writes what it was told; the frames are given. Mutations: frames_mutations.json."""
import contextlib
import io
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

TOOLS = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(TOOLS), str(TOOLS / 'tests'), str(TOOLS / 'frames')]
import check  # noqa: E402
import frames  # noqa: E402
import linked_tree  # noqa: E402
import try_copy  # noqa: E402

A, B = 'src/include/vtr/a/one.hpp', 'src/include/vtr/b/two.hpp'
FILES = {A: 'a', B: 'b', 'libraries/c/include/vtr/c/two.hpp': 'c',
         'src/lamp.cpp': '#include <vtr/a/one.hpp>\n', 'src/more.cpp': '\n',
         'src/iocp_loopback_only.cpp': '\n',
         'libraries/net/tests/other.cpp': '#include <vtr/a/one.hpp>\n', 'mine/one.hpp': 'mine',
         'mine/two.hpp': 'mine', '.gitignore': 'build\n'}


@unittest.skipUnless(shutil.which('ninja'), 'no ninja')
class Try(unittest.TestCase):
    def setUp(self):
        there = tempfile.TemporaryDirectory()
        self.addCleanup(there.cleanup)
        self.root = Path(os.path.realpath(there.name))
        self.build = linked_tree.make(self.root, 'linux-clang')
        for path, text in FILES.items():
            (self.root / path).parent.mkdir(parents=True, exist_ok=True)
            (self.root / path).write_text(text)
        subprocess.run(['git', 'init', '-q'], cwd=self.root, check=True)
        self.out = self.root / 'build/frames/linux-clang-lamp'
        self.frames = [{'f': {'size': 300}, 'g': {'size': 50}}, {'f': {'size': 100},
                                                                 'g': {'size': 50}}]

        def build(preset, targets):
            return subprocess.run(['ninja', '-C', self.build, *targets],
                                  stdout=subprocess.DEVNULL, check=False).returncode == 0
        for one in (patch.object(try_copy, 'ROOT', str(self.root)),
                    patch.object(check, 'build', side_effect=build),
                    patch.object(frames, 'read_binary', side_effect=self.read),
                    patch.object(frames, 'frames', side_effect=lambda found, *_: found)):
            one.start()
            self.addCleanup(one.stop)
        self.asked = []

    def read(self, binary):
        self.asked.append(binary)
        return self.frames[len(self.asked) - 1]

    def told(self, *args):
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            status = frames.main(['try', 'lamp', *args])
        return status, out.getvalue()

    def test_what_includes_the_header_is_compiled_again_with_the_copy_first(self):
        status, out = self.told('--copy', str(self.root / 'mine/one.hpp'))
        self.assertEqual(status, 0, out)
        over = self.out / 'include'
        self.assertEqual((over / 'vtr/a/one.hpp').read_text(), 'mine')
        source = [linked_tree.built(self.out / name)[1] for name in ('0.o', '1.o')]
        self.assertEqual([w[0] for w in source], ['-I%s' % over] * 2)
        self.assertEqual([Path(w[w.index('-c') + 1]).name for w in source],
                         ['lamp.cpp', 'other.cpp'])  # and not more.cpp
        first, more, guard = linked_tree.OBJECTS
        words = linked_tree.built(self.out / 'lamp')[1]
        self.assertEqual(words[1:5], [str(self.out / '0.o'), more, guard, str(self.out / '1.o')])
        self.assertLess(words.index(str(self.out / '1.o')), words.index('v/net/vtr_net.lib'))
        self.assertEqual(self.asked, [str(self.build / 'v/lamp/lamp.exe'), str(self.out / 'lamp')])
        self.assertIn('lamp on linux-clang with vtr/a/one.hpp, 2 source(s) compiled again', out)
        self.assertIn('  -200     300 ->    100  f\n', out)
        self.assertIn('largest in the tree: 300  f\nlargest with the copy: 100  f\n', out)

    def test_the_tree_and_its_build_stay_as_they_are(self):
        check.build('linux-clang', ['lamp'])

        def files():
            return {p: p.read_bytes() for p in self.root.rglob('*') if p.is_file() and
                    self.out not in p.parents}
        before = files()
        self.assertEqual(self.told('--copy', str(self.root / 'mine/one.hpp'))[0], 0)
        self.assertEqual({p for p, text in files().items() if before.get(p) != text}, set())

    def fails(self, why, *args):
        status, out = self.told(*args)
        self.assertEqual(status, 1, out)
        self.assertIn(why, out)
        self.assertEqual(self.asked, [])

    def test_a_copy_that_stands_for_no_one_header_is_refused(self):
        two = str(self.root / 'mine/two.hpp')
        self.fails('the tree has 2 headers two.hpp: say which with', '--copy', two)
        self.fails('no such file', '--copy', 'nosuch.hpp')

    def test_a_header_that_the_tree_does_not_have_is_there_for_a_copy(self):
        one, new = self.root / 'mine/one.hpp', self.root / 'mine/part.hpp'
        new.write_text('new')
        self.fails('the tree has no headers part.hpp: for a new one, say the name that #include '
                   'has, --copy %s=vtr/x/part.hpp' % new, '--copy', str(new))
        both = ['--copy', str(one), '--copy', '%s=vtr/a/part.hpp' % new]
        self.fails('nothing that is compiled with the copies reads one', *both)
        self.fails('nothing that is compiled with the copies reads one', *both[2:])
        # The stand-in reads the includes of sources alone, so one of these has the new header's.
        (self.root / 'src/lamp.cpp').write_text('#include <vtr/a/one.hpp>\n'
                                                '#include <vtr/a/part.hpp>\n')
        status, out = self.told(*both)
        self.assertEqual(status, 0, out)
        self.assertEqual((self.out / 'include/vtr/a/part.hpp').read_text(), 'new')
        self.assertIn('with vtr/a/one.hpp, vtr/a/part.hpp, 2 source(s) compiled again', out)

    def test_nothing_is_built_while_a_mutant_is_in_the_tree(self):
        with patch.object(try_copy.held, 'refusal', return_value='[REFUSED] x'):
            self.assertEqual(self.told('--copy', str(self.root / 'mine/one.hpp')),
                             (2, '[REFUSED] x\n'))

    def test_a_program_without_the_header_is_no_answer(self):
        self.fails('lamp is not built from vtr/b/two.hpp', '--copy', '%s=b/two.hpp' % (
            self.root / 'mine/two.hpp'))

    def test_a_copy_that_no_source_reads_is_no_answer(self):
        (self.root / 'src/lamp.cpp').write_text('#include <../../%s>\n' % A)  # past every -I
        self.fails("lamp.cpp still reads the tree's vtr/a/one.hpp", '--copy',
                   str(self.root / 'mine/one.hpp'))

    def test_a_program_without_frames_is_no_answer(self):
        self.frames = [{}, {}]
        status, out = self.told('nosuch', '--copy', str(self.root / 'mine/one.hpp'))
        self.assertEqual(status, 1)
        self.assertIn('no coroutine frame matches nosuch in it', out)


if __name__ == '__main__':
    unittest.main()
