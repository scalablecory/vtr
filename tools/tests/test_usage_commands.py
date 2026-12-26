"""tools/usage/usage_commands.py: the commands of a document's `sh` blocks, in a tree of the test's
own. Mutations: tools/tests/usage_commands_mutations.json."""
import json
from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'usage'))
import usage_commands  # noqa: E402

GOOD = '''# x

```sh
cmake -B build            # tools/gone.sh is only a remark
tools/a.sh                # once: it's built
```

tools/gone.sh in the prose, and a block of another kind:

```text
tools/gone.sh
```

```sh
./tools/run.py web --host uefi-x86_64 --port 8080
tools/check.py test one,two "a case"
tools/check.py test --like word
tools/ci.sh inner json
tools/ci.sh deps
```
'''


class Commands(unittest.TestCase):
    def setUp(self):
        d = tempfile.TemporaryDirectory()
        self.addCleanup(d.cleanup)
        self.root = Path(d.name)
        (self.root / 'tools').mkdir()
        for name in ('a.sh', 'run.py', 'check.py', 'ci.sh'):
            (self.root / 'tools' / name).write_text('')
            (self.root / 'tools' / name).chmod(0o755)
        (self.root / 'tools/run_apps.json').write_text(json.dumps(
            {'web': {'hosts': {'uefi-x86_64': {}}}}))

    def problems(self, text, **names):
        names = names or {'components': {'json': {}}, 'tests': {'one', 'two'}}
        return usage_commands.problems(text, str(self.root), **names)

    def test_what_can_be_typed_passes(self):
        self.assertEqual(self.problems(GOOD), [])

    def test_a_name_that_is_not_there_is_named_with_its_line(self):
        for old, new, line, why in (
                ('tools/a.sh ', 'tools/b.sh ', 5, 'there is no tools/b.sh'),
                ('py web', 'py wep', 15, "'wep'"),
                ('uefi-x86_64', 'uefi-x86', 15, "'uefi-x86'"),
                ('uefi-x86_64', 'linux', 15, 'web has no linux build'),
                ('--port', '--prot', 15, '--prot'),
                ('one,two', 'one,tow', 16, 'there is no test tow'),
                ('inner json', 'inner jason', 18, 'there is no component jason')):
            with self.subTest(new):
                p, = self.problems(GOOD.replace(old, new))
                self.assertTrue(p.startswith('line %d: ' % line), p)
                self.assertIn(why, p)

    def test_a_script_that_is_not_executable_is_named(self):
        (self.root / 'tools/a.sh').chmod(0o644)
        self.assertEqual(self.problems(GOOD),
                         ['line 5: tools/a.sh cannot be run: it is not executable'])

    def test_a_command_over_two_lines_keeps_the_lines_after_it_in_place(self):
        text = '```sh\ntools/check.py test \\\n  one\ntools/b.sh\n```\n'
        self.assertEqual(self.problems(text), ['line 4: there is no tools/b.sh'])

    def test_names_that_nobody_gave_are_not_looked_up(self):
        self.assertEqual(self.problems(GOOD, components=(), tests=()), [])


if __name__ == '__main__':
    unittest.main()
