"""tools/plant.py on a component of the test's own; a function stands for precheck, which reads the
planted file as the real one does. Mutations: plant_mutations.json."""
import json
from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import plant  # noqa: E402
from mutate import apply  # noqa: E402

BUDGETS = {'budgets': {'Clang-async': {'a': 1, 'b': 2}, 'GNU-Debug-async': {'n::f<>': 64, 'g': 8}}}
FILES = {'tests/frames.json': json.dumps(BUDGETS, indent=1) + '\n',
         'USAGE.md': '# x\n\n## A first program\n\ntext\n\n## More\n',
         'include/vtr/x/long.hpp': '#pragma once\n// a longer one\n',
         'include/vtr/x/a.hpp': '// A.\n#pragma once\nint a();\n',
         'tests/x_test.cpp': 'int main() {}\n'}


class Plant(unittest.TestCase):
    def setUp(self):
        d = tempfile.TemporaryDirectory()
        self.addCleanup(d.cleanup)
        self.root, self.d = Path(d.name), Path(d.name, 'libraries/x')
        for name, text in FILES.items():
            path = self.d / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(text, encoding='utf-8')
        self.lines, self.seen = [], []

    def files(self):
        return {name: (self.d / name).read_text() for name in FILES if (self.d / name).is_file()}

    def precheck(self, name, which=0):
        """Finds each fault, with the words of the real one."""
        self.assertEqual(name, 'x')
        now = self.files()
        self.seen.append((which, [n for n in now if now[n] != FILES[n]]))
        out = []
        if '"n::f<>"' not in now.get('tests/frames.json', '"n::f<>"'):
            out.append('   9: n::f<>: 64 B, no budget')
        if '## A first program' not in now['USAGE.md']:
            out.append('    usage: x: USAGE.md: no section "A first program"')
        if 'vtr_planted_type' in now['include/vtr/x/a.hpp']:
            out.append('[FAIL] sweep --alone: 1 checked, 1 with an error, 1 distinct')
        if '[n]() -> planted_task' in now['tests/x_test.cpp']:
            out.append('error: x [cppcoreguidelines-avoid-capturing-lambda-coroutines]')
        return int(bool(out)), '\n'.join(['[ok] format', *out])

    def plant(self, run=None):
        status = plant.plant(self.root, 'x', self.d, run or self.precheck, self.lines.append)
        self.assertEqual(self.files(), {n: FILES[n] for n in self.files()})  # as they were
        return status

    def words(self):
        return [l.partition(']')[0] for l in self.lines[:-1]]

    def test_each_fault_is_planted_alone_and_found(self):
        self.assertEqual(self.plant(), 0)
        self.assertEqual(self.words(), ['[found'] * 4)
        self.assertEqual(self.seen, [(0, []), (1, ['tests/frames.json']), (2, ['USAGE.md']),
                                     (3, ['include/vtr/x/a.hpp']), (4, ['tests/x_test.cpp'])])
        self.assertRegex(self.lines[0], r'^\[found\] a frame budget that is missing, in '
                                        r'libraries/x/tests/frames\.json \(\d')
        self.assertEqual(self.lines[-1], '4 of 4 faults found, 0 not planted')

    def test_a_check_that_became_blind_is_told_from_another_failure(self):
        def run(name, which=0):
            status, out = self.precheck(name, which)
            if which == 2:
                return 0, ''
            if which == 3:
                return 1, '[ok] format\n    [FAIL] build x (3 s)\n[FAIL] tidy'
            return status, out
        self.assertEqual(self.plant(run), 1)
        self.assertEqual(self.words(), ['[found', '[not found', '[wrong plant', '[found'])
        self.assertIn('USAGE.md: precheck passed (', self.lines[1])
        self.assertIn(', but [FAIL] build x (3 s) (', self.lines[2])
        self.assertEqual(self.lines[-1], '2 of 4 faults found, 0 not planted')

    def test_the_text_without_a_failure_is_not_found(self):
        self.assertEqual(plant.verdict(0, 'n: no budget', 'no budget')[0], 'not found')

    def test_a_tree_that_fails_already_is_left_alone(self):
        self.assertEqual(self.plant(lambda name, which=0: (
            self.seen.append(which), (1, '[FAIL] format'))[1]), 2)
        self.assertEqual(self.seen, [0])
        self.assertEqual(len(self.lines), 1)
        self.assertIn('fails without a fault, so nothing is planted: [FAIL] format', self.lines[0])

    def test_what_a_component_has_not_is_named(self):
        (self.d / 'tests/frames.json').unlink()
        self.assertEqual(self.plant(), 0)
        self.assertEqual(self.lines[0], '[skip] a frame budget that is missing: nothing in x to '
                                        'plant it in')
        self.assertEqual(self.lines[-1], '3 of 3 faults found, 1 not planted')

    def test_no_fault_planted_is_no_pass(self):
        for name in FILES:
            (self.d / name).unlink()
        self.assertEqual(self.plant(lambda name, which=0: (0, '')), 2)

    def test_a_stop_puts_the_file_back(self):
        def run(name, which=0):
            if which == 3:
                raise KeyboardInterrupt
            return self.precheck(name, which)
        with self.assertRaises(KeyboardInterrupt):
            self.plant(run)
        self.assertEqual(self.files(), FILES)
        self.assertEqual([p.name for p in Path(self.root, 'build/mutate').iterdir()], ['lock'])

    def test_it_does_not_run_beside_a_mutation_run(self):
        lock, _ = apply.take_lock(apply.Tree(str(self.root)))
        with lock:
            self.assertEqual(self.plant(), 2)
        self.assertEqual(self.seen, [])
        self.assertIn('[REFUSED] tools/mutate.py (PID ', self.lines[0])


if __name__ == '__main__':
    unittest.main()
