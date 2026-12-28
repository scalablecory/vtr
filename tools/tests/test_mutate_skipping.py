"""tools/mutate/skipping.py: a test with a case that skips here is named with its cases before the
mutants are compiled. The tool runs in a repository of the test's own whose check.py answers as the
real one does. Mutations: mutate_mutations.json."""
import json
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
import test_mutate_since  # noqa: E402

CASES = ('TEST_CASE("a first one") {\n  CHECK(1);\n}\n'
         'TEST_CASE("a second"\n          " one") {\n}\n'
         'TEST_CASE("needs %s") {\n  SKIP("no card");\n}\n')
# The marker in two pieces: a mutation run reads this test's failure.
CHECK_PY = '''import sys
import pathlib
ROOT = '/not/here'  # mutate.py imports this file as well, to configure the preset again
if __name__ != '__main__':
    sys.argv = ['', '-p', '', '']
name = sys.argv[sys.argv.index('-p') + 2]
case = sys.argv[sys.argv.index('-p') + 3:]
log = pathlib.Path('build/logs/linux-gcc-test-%s.log' % name)
log.parent.mkdir(parents=True, exist_ok=True)
if name.endswith('card_test') and not case:
    log.write_text('16: skipped: no card\\n16: ' + 'SKIP' + 'PED: needs a card\\n16: 3 test(s)\\n')
    print('[SKIP] test linux-gcc %s: ' % name + 'SKIP' + 'PED, not passed; known: no card')
    sys.exit(1)
print('[ok] test linux-gcc ' + name)
'''


def entry(**kw):
    return dict({'file': 'lib/card/src/card.cpp', 'from': 'return 1;', 'to': 'return 2;',
                 'test': 'lib_card_test', 'why': 'w'}, **kw)


class Skipping(test_mutate_since.WithTool):
    def setUp(self):
        super().setUp()
        self.write('.gitignore', 'build/\n')
        self.write('tools/check.py', CHECK_PY)
        self.write('lib/card/src/card.cpp', 'int f() { return 1; }\n')
        self.write('lib/card/tests/card_test.cpp', CASES % 'a card')
        self.write('lib/card/tests/plain_test.cpp', 'TEST_CASE("plain") {\n}\n')

    def run_of(self, *entries, args=()):
        self.write('one_mutations.json', json.dumps(entries))
        self.git('add', '-A')
        return self.run_tool('--spec', 'one_mutations.json', *args).stdout

    def test_the_case_and_a_filter_are_told_before_the_mutants_are_compiled(self):
        self.write('lib/card/tests/other_test.cpp', CASES % 'another')  # it may, and does not
        out = self.run_of(entry(), entry(to='return 3;'), entry(test='lib_other_test'),
                          entry(to='return 4;', filter='a first one'))
        self.assertIn(
            '    skips here: "needs a card"\n    2 entries without a "filter" cannot be judged '
            'here for it: give each the case that kills it, "filter": one of "a first one", '
            '"a second one"\n', out)
        self.assertLess(out.index('skips here: '), out.index('mutate: compile: '))
        self.assertEqual(out.count('[SKIPS HERE]'), 1)  # and that test does not run again
        self.assertIn('; 2 NOT RUN, their oracle skips here', out)

    def test_other_oracles_wait_for_the_compile(self):
        for one in (entry(test='lib_plain_test'), entry(filter='a first one'),
                    entry(cmd='true')):
            out = self.run_of(one)
            self.assertLess(out.index('mutate: compile: '), out.index('mutate: baseline: '))
            self.assertNotIn('skips here: ', out)

    def test_a_test_of_one_case_has_no_other_to_name_and_of_many_eight_are(self):
        self.write('lib/card/tests/card_test.cpp', 'TEST_CASE("needs a card") {\n SKIP("x");\n}\n')
        out = self.run_of(entry())
        self.assertIn('    skips here: "needs a card"\nmutate: ', out)
        self.write('lib/card/tests/card_test.cpp', CASES % 'a card' + ''.join(
            'TEST_CASE("case %d") {\n}\n' % i for i in range(7)))
        out = self.run_of(entry())
        self.assertIn('    1 entry without', out)
        self.assertIn('"case 5" and 1 more\n', out)


if __name__ == '__main__':
    unittest.main()
