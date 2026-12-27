"""tools/named_files.py: which components name a changed file of another one, on a small repository,
and the line of `check.py gate` about them. Mutations: tools/tests/merge_mutations.json."""
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import gate  # noqa: E402
import named_files  # noqa: E402

KNOWN = {'web': 'examples/web', 'shop': 'examples/shop', 'net': 'libraries/net/net'}
TREE = {
    'examples/web/docs/README.md': '', 'examples/web/docs/shot.png': '',
    'examples/web/docs/other-shot.png': '', 'examples/web/web.cpp': '',
    'examples/web/show.py': 'shot.png', 'examples/web/notes': '',
    'examples/shop/README.md': 'web.cpp',  # a document is no reader
    'examples/shop/make.py': 'x = "docs/shot.png", "my-other-shot.png", "README.md", notes\n',
    'examples/shop/shop.cpp': '#include "web.cpp"',  # `affected-tests` knows that one
    'libraries/net/net/CMakeLists.txt': 'add_test(NAME x COMMAND web/docs/README.md)',
    'showcases/web.md': '', 'tools/run.py': 'web.cpp', 'README.md': ''}


class Readers(unittest.TestCase):
    def setUp(self):
        d = tempfile.TemporaryDirectory()
        self.addCleanup(d.cleanup)
        self.root = d.name
        for path, text in TREE.items():
            self.write(path, text)
        subprocess.run(['git', 'init', '-q'], cwd=self.root, check=True)
        subprocess.run(['git', 'add', '-A'], cwd=self.root, check=True)

    def write(self, path, text):
        to = Path(self.root, path)
        to.parent.mkdir(parents=True, exist_ok=True)
        to.write_text(text)

    def of(self, *changed):
        return named_files.readers(self.root, changed, KNOWN)

    def test_a_script_that_names_a_file_of_another_component(self):
        self.assertEqual(self.of('examples/web/docs/shot.png'), {
            'shop': {'examples/web/docs/shot.png': 'examples/shop/make.py'}})

    def test_a_name_that_ends_another_or_that_many_have_says_nothing(self):
        self.assertEqual(self.of('examples/web/docs/other-shot.png'), {})
        self.assertEqual(self.of('examples/shop/README.md'), {})
        self.assertEqual(self.of('examples/web/docs/README.md'), {
            'net': {'examples/web/docs/README.md': 'libraries/net/net/CMakeLists.txt'}})
        self.assertEqual(self.of('examples/web/notes'), {})  # a word like any other

    def test_neither_a_document_nor_a_source_nor_a_tool_reads(self):
        self.assertEqual(self.of('examples/web/web.cpp'), {})
        self.write('examples/shop/lines.toml', 'program = "web.cpp"')
        subprocess.run(['git', 'add', '-A'], cwd=self.root, check=True)
        self.assertEqual(list(self.of('examples/web/web.cpp')), ['shop'])

    def test_a_showcase_counts_and_a_file_of_nobody_does_not(self):
        self.write('examples/shop/make.py', 'read("showcases/web.md"), "run.py"')
        self.assertEqual(list(self.of('showcases/web.md', 'tools/run.py')), ['shop'])
        self.assertEqual(self.of('tools/run.py'), {})

    def test_a_reader_that_is_deleted_is_none(self):
        Path(self.root, 'examples/shop/make.py').unlink()
        self.assertEqual(self.of('examples/web/docs/shot.png'), {})

    def test_the_line_names_three_files(self):
        files = {'a/%s.png' % c: 'b/make.py' for c in 'abcde'}
        self.assertEqual(named_files.said('shop', files), 'shop names a.png (make.py), b.png '
                         '(make.py), c.png (make.py) and 2 more')

    def test_a_gate_names_them_with_their_command(self):
        def lines(*names, changed=('examples/web/docs/shot.png', 'showcases/web.md')):
            with patch.object(gate, 'ROOT', self.root), \
                    patch.object(gate, 'changed_since_main', return_value=set(changed)), \
                    patch.object(gate.own_tests, 'components', return_value=KNOWN):
                return gate.named_elsewhere(names, KNOWN)
        self.assertEqual(lines('web'), ['[note] shop names shot.png (make.py), changed: '
                                        'tools/check.py gate shop --only tests'])
        self.assertEqual(lines('web', 'shop'), [])
        self.assertEqual(lines('net'), [])  # another's change is not this gate's


if __name__ == '__main__':
    unittest.main()
