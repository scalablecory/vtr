"""tools/check-deps/typeinfo_names.py: every no-OS compile command merges type-info names.
Mutations: tools/tests/typeinfo_names_mutations.json."""
import contextlib
import io
import json
import os
from pathlib import Path
import shutil
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'check-deps'))
import typeinfo_names

GOOD = '/usr/bin/g++ -DVTR_X=1 -D__GXX_MERGED_TYPEINFO_NAMES=1 -c a.cpp'


class Trees(unittest.TestCase):
    def setUp(self):
        self.root = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, self.root)

    def tree(self, name, freestanding, entries):
        path = os.path.join(self.root, name)
        os.makedirs(path)
        with open(os.path.join(path, 'CMakeCache.txt'), 'w') as f:
            f.write('VTR_FREESTANDING:BOOL=%s\n' % ('ON' if freestanding else 'OFF'))
        if entries is not None:
            with open(os.path.join(path, 'compile_commands.json'), 'w') as f:
                json.dump(entries, f)
        return path

    def run_main(self, argv):
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            status = typeinfo_names.main(argv)
        return status, out.getvalue()

    def test_only_no_os_trees_are_read(self):
        self.tree('hosted', False, [])
        self.tree('rv', True, [])
        self.assertEqual([os.path.basename(t) for t in typeinfo_names.no_os_trees(self.root)],
                         ['rv'])

    def test_every_command_with_the_define_passes(self):
        t = self.tree('rv', True, [{'file': 'a.cpp', 'command': GOOD},
                                   {'file': 'b.cpp', 'arguments': ['g++', '-D',
                                    '__GXX_MERGED_TYPEINFO_NAMES=1', '-c', 'b.cpp']}])
        status, out = self.run_main([t])
        self.assertEqual(status, 0)
        self.assertIn('2 compile commands', out)

    def test_a_command_without_it_fails(self):
        t = self.tree('rv', True, [{'file': 'a.cpp', 'command': GOOD},
                                   {'file': 'b.cpp', 'command': 'g++ -DOTHER=1 -c b.cpp'}])
        status, out = self.run_main([t])
        self.assertEqual(status, 1)
        self.assertIn('b.cpp is compiled without', out)
        self.assertNotIn('a.cpp is', out)

    def test_another_value_or_a_mention_is_not_the_define(self):
        for command in ('g++ -D__GXX_MERGED_TYPEINFO_NAMES=0 -c a.cpp',
                        'g++ -D__GXX_MERGED_TYPEINFO_NAMES=10 -c a.cpp'):
            with self.subTest(command):
                t = self.tree(command[-12:-8], True, [{'file': 'a.cpp', 'command': command}])
                status, _ = self.run_main([t])
                self.assertEqual(status, 1)

    def test_a_tree_never_built_is_skipped(self):
        t = self.tree('rv', True, None)
        status, out = self.run_main([t])
        self.assertEqual(status, 0)
        self.assertIn('skipped', out)


if __name__ == '__main__':
    unittest.main()
