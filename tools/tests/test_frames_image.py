"""`frames.py list --image PRESET TARGET` (tools/frames/image.py), on the build tree of
linked_tree.py, whose compiler writes what it was told; the symbols and the frames are given.
Mutations: frames_mutations.json."""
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
import image  # noqa: E402
import linked_tree  # noqa: E402

LAMP, MORE, GUARD = linked_tree.OBJECTS
OTHER = 'v/net/CMakeFiles/net.dir/other.cpp.obj'


def frame(name, size, *holds):
    return {'name': name + '.coro_frame_ty', 'size': size, 'members': [
        {'name': 'm', 'type': h + '.coro_frame_ty', 'offset': 8} for h in holds]}


class LinkedOnes(unittest.TestCase):
    def test_what_the_linker_dropped_is_not_told_but_what_a_kept_frame_holds_is(self):
        structs = [frame('kept', 300, 'inner'), frame('inner', 100, 'innermost'),
                   frame('innermost', 50), frame('dropped', 900, 'its'), frame('its', 40),
                   {'name': 'gcc.Frame', 'size': 7, 'members': []},
                   {'name': 'int_holder', 'size': 4, 'members': []}]
        found = image.linked_ones(structs, ['kept.resume', 'gcc.actor', 'int_holder', 'main'])
        self.assertEqual([s['name'].rsplit('.', 1)[0] for s in found],
                         ['kept', 'inner', 'innermost', 'gcc'])

    def test_a_frame_is_told_once_however_deep_it_holds_itself(self):
        structs = [frame('a', 9, 'b'), frame('b', 8, 'a'), frame('a', 11)]
        self.assertEqual(image.linked_ones(structs, ['a.destroy']), structs)


@unittest.skipUnless(shutil.which('ninja'), 'no ninja')
class Image(unittest.TestCase):
    def setUp(self):
        there = tempfile.TemporaryDirectory()
        self.addCleanup(there.cleanup)
        self.root = Path(os.path.realpath(there.name))
        self.build = linked_tree.make(self.root, 'board')
        for path in ('src/lamp.cpp', 'src/more.cpp', 'src/iocp_loopback_only.cpp',
                     'libraries/net/tests/other.cpp'):
            (self.root / path).parent.mkdir(parents=True, exist_ok=True)
            (self.root / path).write_text('\n')
        self.out = self.root / 'build/frames/board-lamp-g'
        # What each object and the image hold; the guard has no coroutine, as most have none.
        self.symbols = {LAMP: ['main', 'f.resume', 'f.resume.cold'], MORE: ['g.actor'],
                        GUARD: ['resume'], OTHER: ['h.destroy'],
                        'v/lamp/lamp.exe': ['main', 'f.resume', 'h.destroy']}
        self.read = []
        self.built = True

        def build(_, targets):
            return self.built and subprocess.run(['ninja', '-C', self.build, *targets],
                                                 stdout=subprocess.DEVNULL).returncode == 0

        def read(path):
            self.read.append(path)
            return {0: [frame('f', 300)], 1: [frame('g', 900)], 3: [frame('h', 40)]}[
                int(Path(path).stem)]
        for one in (patch.object(image.try_copy, 'ROOT', str(self.root)),
                    patch.object(image, 'symbols', side_effect=lambda p, _: self.symbols[p]),
                    patch.object(check, 'preset_names', return_value=['board', 'x']),
                    patch.object(check, 'build', side_effect=build),
                    patch.object(frames, 'demangle', side_effect=lambda names: names),
                    patch.object(frames, 'read_binary', side_effect=read)):
            one.start()
            self.addCleanup(one.stop)

    def told(self, *args):
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            status = frames.main(['list', *args])
        return status, out.getvalue(), err.getvalue()

    def test_the_image_s_sources_with_a_coroutine_are_compiled_again_with_debug_information(self):
        status, out, err = self.told('--image', 'board', 'lamp')
        self.assertEqual((status, out), (0, '   300  f\n    40  h\n'), err)  # g was dropped
        self.assertIn('lamp on board: 3 source(s) with a coroutine compiled again with -g', err)
        self.assertEqual(self.read, [str(self.out / n) for n in ('0.o', '1.o', '3.o')])
        where, words = linked_tree.built(self.out / '3.o')
        self.assertEqual(where, str(self.build))
        self.assertIn('-Dx=0', words)  # as its preset compiles it
        self.assertEqual(words[words.index('-c') - 1], '-g')
        self.assertTrue(words[words.index('-c') + 1].endswith('libraries/net/tests/other.cpp'))

    def test_the_preset_s_build_stays_as_it_is_and_an_old_answer_goes(self):
        check.build('board', ['lamp'])
        self.out.mkdir(parents=True)
        (self.out / '9.o').write_text('old')

        def files():
            return {p: p.read_bytes() for p in self.build.rglob('*') if p.is_file()}
        before = files()
        self.assertEqual(self.told('--image', 'board', 'lamp')[0], 0)
        self.assertEqual({p for p, text in files().items() if before.get(p) != text}, set())
        self.assertFalse((self.out / '9.o').exists())

    def test_the_other_words_of_list_stay(self):
        self.assertEqual(self.told('--members', '1', 'lamp', 'h', '--image', 'board')[:2],
                         (0, '    40  h\n'))
        status, out, err = self.told('--image', 'board', 'lamp', 'nosuch')
        self.assertEqual((status, out), (1, ''))
        self.assertTrue(err.endswith('no coroutine frame matches nosuch in lamp\n'), err)

    def test_what_it_refuses(self):
        for args, status, said in (
                (['--image'], 2, 'takes one preset'),
                (['--image', '--nested', 'lamp'], 2, 'takes one preset'),
                (['--image', 'x', 'lamp', '--image', 'board'], 2, 'takes one preset'),
                (['--image', 'board'], 2, "--image board: name the image's target"),
                (['--image', 'nosuch', 'lamp'], 1, "no preset 'nosuch'; there are: board, x"),
                (['--image', 'board', 'both'], 1, 'both is a group of targets, not one program')):
            got = self.told(*args)
            self.assertEqual(got[:2], (status, ''), args)
            self.assertIn(said, got[2])
        with patch.object(image.held, 'refusal', return_value='[REFUSED] x'):
            self.assertEqual(self.told('--image', 'board', 'lamp'),
                             (1, '', '[FAIL] frames list: [REFUSED] x\n'))
        self.built = False
        self.assertEqual(self.told('--image', 'board', 'lamp'), (1, '', ''))  # build says why

    def test_a_source_that_does_not_compile_again_is_no_answer(self):
        (self.build / 'compile_commands.json').write_text(
            (self.build / 'compile_commands.json').read_text().replace('src/more.cpp',
                                                                       'src/bad.cpp'))
        status, out, err = self.told('--image', 'board', 'lamp')
        self.assertEqual((status, out), (1, ''))
        self.assertIn('bad.cpp does not compile with -g:\n    bad.cpp:1:1: error: no such', err)


class Symbols(unittest.TestCase):
    @unittest.skipUnless(shutil.which(image.NM), 'no ' + image.NM)
    def test_a_file_that_is_no_object_is_told(self):
        with self.assertRaisesRegex(image.try_copy.Bad, 'cannot read test_frames_image.py'):
            image.symbols('test_frames_image.py', TOOLS / 'tests')


class NoFrames(unittest.TestCase):
    def test_a_binary_without_any_is_no_empty_answer(self):
        with patch.object(frames, 'read_binary', return_value=[]), \
                contextlib.redirect_stderr(io.StringIO()) as err:
            self.assertEqual(frames.main(['list', 'x.elf']), 1)
        self.assertIn('no coroutine frame in x.elf, which has no debug information (then: list '
                      '--image PRESET TARGET) or no coroutine\n', err.getvalue())


if __name__ == '__main__':
    unittest.main()
