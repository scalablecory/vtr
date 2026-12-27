"""tools/linked.py: the commands of a program, from a build.ninja and a compile database of the
test's own. Mutations: tools/tests/probe_mutations.json."""
from pathlib import Path
import shutil
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import linked  # noqa: E402
import linked_tree  # noqa: E402

FIRST, MORE, GUARD = linked_tree.OBJECTS


@unittest.skipUnless(shutil.which('ninja'), 'no ninja')
class Linked(unittest.TestCase):
    def setUp(self):
        there = tempfile.TemporaryDirectory()
        self.addCleanup(there.cleanup)
        self.root = Path(there.name)

    def program(self, target='lamp', **how):
        return linked.Program(str(linked_tree.make(self.root, **how)), target)

    def test_the_program_and_its_own_sources_in_the_order_of_the_link(self):
        lamp = self.program()
        self.assertEqual((lamp.output, lamp.objects), ('v/lamp/lamp.exe', [FIRST, MORE, GUARD]))
        self.assertEqual([Path(u['file']).name for u in lamp.sources],
                         ['lamp.cpp', 'more.cpp', 'iocp_loopback_only.cpp'])

    def test_a_source_s_command_is_without_the_source_and_what_it_writes(self):
        lamp = self.program()
        self.assertEqual(lamp.compile(lamp.sources[0]), [
            str(self.root / 'cc'), '-I%s/src/include' % self.root, '-Dx=1'])

    def test_the_link_with_other_objects_writes_nothing_into_the_build(self):
        self.assertEqual(self.program().link('/x/new.exe', {FIRST: '/x/a.o', GUARD: None}), [
            str(self.root / 'cc'), '-O2', '/x/a.o', MORE, '-o', '/x/new.exe', '-Xlinker',
            '/pdb:/x/new.exe.lamp.pdb', '-Xlinker', '/implib:/x/new.exe.lamp.lib',
            'v/net/vtr_net.lib'])

    def test_a_link_that_writes_another_file_of_the_build_is_refused(self):
        with self.assertRaisesRegex(linked.Unknown, 'would replace the build'):
            self.program(more='/list:v/lamp/lamp.exe.txt').link('/x/new.exe', {})

    def test_what_is_no_program_is_refused(self):
        build = str(linked_tree.make(self.root))
        for target, why in (('both', 'a group of targets'), ('nosuch', 'unknown target'),
                            ('stamp', 'not linked by a compiler')):
            with self.subTest(target), self.assertRaisesRegex(linked.Unknown, why):
                linked.Program(build, target)

    def test_a_response_file_is_refused(self):
        with self.assertRaisesRegex(linked.Unknown, 'a response file'):
            self.program(rsp=' @long.rsp')


if __name__ == '__main__':
    unittest.main()
