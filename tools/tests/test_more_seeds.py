"""tools/more_seeds.py, on a small program of the test's own that ninja and g++-14 build.
Mutations: tools/tests/more_seeds_mutations.json."""
import contextlib
import io
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import build_at  # noqa: E402
import check  # noqa: E402
import linked  # noqa: E402
import more_seeds  # noqa: E402

CXX = '/usr/bin/g++-14'
# A harness of twelve lines, which prints as vtr's does.
HARNESS = '''#pragma once
#include <cstdio>
#include <string_view>
inline int bad = 0;
struct test { std::string_view name; void (*run)(); };
inline test tests[9];
inline int count = 0;
#define CHECK(x) \\
  ((x) ? 0 : (bad = 1, std::fprintf(stderr, "%s:%d: check failed: %s\\n", __FILE__, __LINE__, #x)))
#define JOIN2(a, b) a##b
#define JOIN(a, b) JOIN2(a, b)
#define TEST_CASE(n) static void JOIN(f, __LINE__)(); \\
  static const int JOIN(r, __LINE__) = (tests[count++] = {n, JOIN(f, __LINE__)}, 0); \\
  static void JOIN(f, __LINE__)()
'''
TEST = '''#include "harness.hpp"
#include <cstdlib>
#include <unistd.h>
TEST_CASE("plain") {
  // for (unsigned seed = 1; seed < 9; ++seed)
  for (unsigned seed = 3; seed <= 5; ++seed)
    CHECK(seed % 7 != 0);
}
TEST_CASE("one loses") {
  int lost = 0;
  const unsigned many = 4;
  for (unsigned long seed = 0; seed < many;
       ++seed) {
    if (seed == 5) std::abort();
    if (seed == 6) std::printf("slow\\n"), std::fflush(stdout), sleep(60);
    if (seed == 7) { CHECK(seed == 0); }
    lost += seed == 2;
  }
  CHECK(lost == 1);
}
static void helper(int from) {
  for (auto seed = from; seed != 3; seed++) { CHECK(seed < 1000); }
}
TEST_CASE("by a helper") { helper(0); }
TEST_CASE("never") {
  if (count > 100)
    for (int seed = 1; seed < 3; ++seed) CHECK(seed);
  for (int seed = 1; seed < 9; seed += 2) CHECK(seed);
  (void)(sim::search(100, 1));
  CHECK(bad == 7);
}
int main(int argc, char** argv) {
  for (int i = 0; i < count; ++i)
    if (argc < 2 || tests[i].name.find(argv[1]) != std::string_view::npos) tests[i].run();
  return bad;
}
'''.replace('#include <cstdlib>', '#include <cstdlib>\nnamespace sim { inline int search(int, int) '
            '{ return 1; } }')
LINES = {n: TEST[:TEST.index(text)].count('\n') + 1 for n, text in {
    'plain': 'for (unsigned seed = 3', 'loses': 'for (unsigned long', 'helper': 'for (auto',
    'never': 'for (int seed = 1; seed < 3', 'steps': 'for (int seed = 1; seed < 9',
    'search': '(void)(sim::search', 'comment': '// for (', 'sum': 'CHECK(lost'}.items()}
# A program with a search, which says what sim::search says with VTR_SEED. One seed never reaches
# the sum that is asked for at its end.
SEARCH = '''#include "../library/library.hpp"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unistd.h>
int main(int argc, char**) {
  if (argc > 1) return 0;
  const int seed = std::getenv("VTR_SEEDS") ? BROKEN_AT : std::atoi(std::getenv("VTR_SEED"));
  if (seed == BROKEN_AT) {
    std::printf("seed %d breaks the rule \\\\"no seven\\\\"\\\\n  a story\\\\n", seed);
    return 1;
  }
  if (seed == 8) {
    std::printf("panic: eight\\\\nin the run of seed 8: VTR_SEED=8\\\\n");
    std::fflush(stdout);
    std::abort();
  }
  if (seed == 9) sleep(60);
  std::printf("seed %d keeps every rule. No other was run\\\\ncheck failed: lost > 20\\\\n", seed);
  return 1;
}
'''.replace('\\\\', '\\')
NINJA = '''rule CC
  command = %s -std=c++23 -Wall -Wextra -Werror -c $in -o $out
rule LINK
  command = : && %s $in -o $out && :
build t/CMakeFiles/a_test.dir/a_test.cpp.o: CC %s/tests/a_test.cpp
build t/a_test: LINK t/CMakeFiles/a_test.dir/a_test.cpp.o
build a_test: phony t/a_test
'''


@unittest.skipUnless(shutil.which('ninja') and shutil.which(CXX), 'no ninja or no g++-14')
class MoreSeeds(unittest.TestCase):
    def setUp(self):
        there = tempfile.TemporaryDirectory()
        self.addCleanup(there.cleanup)
        self.root = Path(there.name).resolve()
        self.build = self.root / 'build/linux-gcc'
        self.build.mkdir(parents=True)
        (self.root / 'tests').mkdir()
        (self.root / 'tests/harness.hpp').write_text(HARNESS)
        self.source = self.root / 'tests/a_test.cpp'
        self.source.write_text(TEST)
        (self.build / 'build.ninja').write_text(NINJA % (CXX, CXX, self.root))
        self.units('a_test')
        for one in (patch.object(more_seeds, 'ROOT', str(self.root)),
                    patch.object(check, 'ensure_configured', return_value=True),
                    patch.object(check, 'preset_names', return_value=['linux-gcc', 'kvm-x86_64']),
                    patch.object(check, 'build', side_effect=self.ninja)):
            one.start()
            self.addCleanup(one.stop)

    def units(self, *targets):
        (self.build / 'compile_commands.json').write_text(json.dumps([
            {'directory': str(self.build), 'file': str(self.source),
             'output': 't/CMakeFiles/%s.dir/a_test.cpp.o' % t,
             'command': '%s -std=c++23 -Wall -Wextra -Werror -o t/CMakeFiles/%s.dir/a_test.cpp.o '
                        '-c %s' % (CXX, t, self.source)} for t in targets]))

    def ninja(self, _preset, targets):
        return subprocess.run(['ninja', '-C', self.build, *targets], check=False,
                              stdout=subprocess.DEVNULL).returncode == 0

    def told(self, place, *args):
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            status = more_seeds.main(['tests/a_test.cpp:%d' % LINES.get(place, 0) if place in LINES
                                      else place, *args])
        return status, out.getvalue()

    def test_the_seeds_that_fail_are_listed_with_their_first_line(self):
        status, out = self.told('plain', '--seeds', '20')
        self.assertEqual(status, 1)
        self.assertIn('seeds 3 to 22 of tests/a_test.cpp:%d, each a process of a_test "plain"\n' %
                      LINES['plain'], out)
        self.assertEqual(out.count('    seed '), 3)
        self.assertIn('    seed 14: tests/a_test.cpp:%d: check failed: seed %% 7 != 0\n' %
                      (LINES['plain'] + 1), out)
        self.assertTrue(out.endswith('3 of 20 seeds (3 to 22) failed\n'), out)
        self.assertEqual(self.source.read_text(), TEST)

    def test_no_fault_passes_and_a_first_seed_can_be_given(self):
        status, out = self.told('plain', '--seeds', '6', '--first', '8')
        self.assertEqual((status, out.splitlines()[-1]), (
            0, '[ok] more_seeds tests/a_test.cpp:%d: 0 of 6 seeds (8 to 13) failed' %
            LINES['plain']))

    def test_a_crash_a_hang_and_a_sum_behind_the_loop_are_told_apart(self):
        status, out = self.told('loses', '--seeds', '9', '--timeout', '2', '-j', '9')
        self.assertEqual(status, 1)
        self.assertIn('    seed 5: SIGABRT: no output\n', out)
        self.assertIn('    seed 6: still ran after 2 s\n', out)
        self.assertIn('    seed 7: tests/a_test.cpp:%d: check failed: seed == 0\n' %
                      (LINES['loses'] + 4), out)
        self.assertEqual(out.count('    seed '), 3)
        self.assertIn('    behind the loop, where a test may ask for a sum over its seeds: 5 '
                      'seeds, as 0: tests/a_test.cpp:%d: check' % LINES['sum'], out)

    def test_a_loop_in_a_function_runs_with_the_whole_program(self):
        status, out = self.told('helper', '--seeds', '2', '--first', '999')
        self.assertEqual(status, 1)
        self.assertIn('each a process of a_test\n', out)
        self.assertIn('check failed: seed < 1000', out)

    def test_the_cases_that_call_that_function_can_be_named(self):
        status, out = self.told('helper', '--seeds', '2', '--case', 'by a')
        self.assertEqual((status, 'each a process of a_test "by a"\n' in out), (0, True))
        status, out = self.told('helper', '--seeds', '2', '--case', 'plain')
        self.assertEqual((status, 'did not reach the loop' in out), (2, True))

    def test_a_long_run_is_said_after_its_first_seed(self):
        def slow(*_):
            clock[0] += 30
            return True, True, ''
        clock = [0]
        with patch.object(more_seeds, 'one_seed', side_effect=slow), \
                patch.object(more_seeds.time, 'monotonic', side_effect=lambda: clock[0]):
            self.assertIn('[note] the first took 30.0 s, so all may take 5 minutes; --case TEXT',
                          self.told('helper', '--seeds', '9', '-j', '1')[1])
            self.assertNotIn('[note]', self.told('helper', '--seeds', '3', '-j', '1')[1])

    def test_an_option_given_twice_is_refused(self):
        with contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit) as ended:
            self.told('plain', '--seeds', '3', '--seeds', '4')
        self.assertEqual(ended.exception.code, 2)

    def test_that_every_seed_fails_is_said_to_be_odd(self):
        _, out = self.told('helper', '--seeds', '2', '--first', '1000')
        self.assertIn('failed: all, so look first at the copy', out)
        # The line that failed is one of the loop, or it would be a sum's.
        self.assertEqual(out.count('    seed '), 2)

    def test_a_loop_that_is_not_reached_does_not_pass(self):
        status, out = self.told('never', '--seeds', '2')
        self.assertEqual(status, 2)
        self.assertIn('not looked at: 1 of 1 processes did not reach the loop', out)
        self.assertNotIn('[ok]', out)

    def test_what_is_no_loop_over_seeds_is_refused(self):
        for place, why in (('steps', 'no loop `for'), ('comment', 'no loop `for'),
                           ('search', 'that is a sim::search, which needs no copy: VTR_SEEDS='),
                           ('sum', 'no loop `for'),
                           ('tests/a_test.cpp:999', 'the file has'),
                           ('tests/a_test.cpp:0', 'the file has'),
                           ('tests/a_test.cpp', 'say FILE:LINE'), ('nosuch.cpp:3', 'no such file'),
                           ('../a.cpp:3', 'no such file')):
            with self.subTest(place):
                status, out = self.told(place)
                self.assertEqual((status, out.count('\n')), (2, 1))
                self.assertIn('not looked at: ' + why, out)

    def test_a_program_that_does_not_build_never_runs_an_old_one(self):
        self.assertEqual(self.told('plain', '--seeds', '3')[0], 0)
        real = more_seeds.PRELUDE
        with patch.object(more_seeds, 'PRELUDE', real + 'int x = nosuch;\n'):
            status, out = self.told('plain', '--seeds', '3')
        self.assertEqual(status, 2)
        self.assertIn('not looked at: the copy does not compile:\n', out)
        self.assertIn('nosuch', out)
        self.assertFalse((self.root / 'build/more_seeds/linux-gcc-a_test/a_test').exists())
        self.source.write_text(TEST + 'broken')
        status, out = self.told('plain', '--seeds', '3')
        self.assertEqual((status, 'a_test does not build' in out), (2, True))

    def test_which_program_is_asked_when_there_are_several(self):
        self.units('a_test', 'b_test')
        status, out = self.told('plain')
        self.assertEqual((status, 'say --target a_test|b_test' in out), (2, True))
        self.assertEqual(self.told('plain', '--target', 'a_test', '--seeds', '2')[0], 0)
        status, out = self.told('plain', '--target', 'nosuch')
        self.assertEqual((status, 'nosuch is not built from it, but a_test, b_test' in out),
                         (2, True))
        self.units()
        status, out = self.told('plain')
        self.assertEqual((status, 'nothing on this preset is built from it' in out), (2, True))

    def test_a_preset_whose_programs_do_not_run_here_is_refused(self):
        for preset in ('kvm-x86_64', 'linux-nosuch'):
            status, out = self.told('plain', '-p', preset)
            self.assertEqual((status, 'is not a preset whose programs run here' in out),
                             (2, True))

    def compared(self, *args, here=100, there=100, source=SEARCH, preset='linux-gcc'):
        """A test with a search, whose rule breaks at the seed `here`, and with the library of
        the commit `old` at `there`. That commit's own test breaks at every seed."""
        self.source.write_text(source)
        old = self.root / 'a worktree'
        shutil.rmtree(old, ignore_errors=True)
        for folder, seed in ((self.root, here), (old, there)):
            (folder / 'library').mkdir(parents=True, exist_ok=True)
            (folder / 'library/library.hpp').write_text('#define BROKEN_AT %d\n' % seed)
        (old / 'tests').mkdir()
        (old / 'tests/a_test.cpp').write_text('int main() { __builtin_trap(); }')
        for folder, deps in ((self.root, 'a b'), (old, 'a')):
            (folder / 'CMakeLists.txt').write_text('vtr_test(NAME a_test DEPS %s)\n' % deps)
        (self.build / 't/CMakeFiles/a_test.dir/a_test.cpp.o').unlink(missing_ok=True)

        @contextlib.contextmanager
        def worktree(rev, root):
            self.assertEqual((rev, root), ('old', str(self.root)))
            yield 'abcdef', str(old)

        def in_worktree(_check, _sha, _preset, targets, out, tree):
            self.assertEqual(Path(tree, 'CMakeLists.txt').read_text(),
                             'vtr_test(NAME a_test DEPS a b)\n')
            made = subprocess.run([CXX, '%s/tests/%s.cpp' % (tree, targets[0]), '-o',
                                   '%s/%s' % (out, targets[0])], capture_output=True, text=True)
            if made.returncode:
                raise build_at.Failed('build at abcdef failed', None, made.stderr.splitlines())

        with patch.object(build_at, 'worktree', worktree), \
                patch.object(build_at, 'in_worktree', in_worktree):
            return self.told('a_test', '--at', 'old', '-p', preset, *args)

    def test_a_fault_that_another_commit_does_not_have_is_new(self):
        status, out = self.compared('--seed', '7', here=7)
        self.assertEqual((status, out), (0, '''    seed 7 here: breaks the rule "no seven"
    seed 7 at old: keeps every rule
[ok] more_seeds a_test: 1 of 1 seeds break a rule here, 0 at old
'''))

    def test_a_fault_that_another_commit_has_too_is_old(self):
        status, out = self.compared('--seed', '6,7', here=7, there=7)
        self.assertEqual((status, out.splitlines()[-3:]), (1, [
            '    seed 7 here: breaks the rule "no seven"',
            '    seed 7 at old: breaks the rule "no seven"',
            '[FAIL] more_seeds a_test: 1 of 2 seeds break a rule here, 1 at old']))
        self.assertIn('    seed 6 at old: keeps every rule\n', out)

    def test_a_crash_and_a_hang_break_a_seed(self):
        status, out = self.compared('--seed', '8,9', '--timeout', '2', here=0, there=0)
        self.assertEqual(status, 1)
        self.assertIn('    seed 8 at old: ends the program: panic: eight\n', out)
        self.assertIn('    seed 9 at old: still ran after 2 s\n', out)

    def test_a_sum_that_one_seed_cannot_reach_breaks_nothing(self):
        # And seeds that a person's shell still asks for are not what is run.
        with patch.dict(more_seeds.os.environ, VTR_SEEDS='1-9'):
            self.assertEqual(self.compared('--seed', '5')[0], 0)

    def test_what_no_search_tried_is_not_looked_at(self):
        status, out = self.compared('--seed', '5', '--case', 'nosuch')
        self.assertEqual((status, out), (2, 'more_seeds: not looked at: seed 5 here: no search '
                                            'tried it: no output (exit 0)\n'))

    def test_what_has_no_program_at_that_commit_is_not_looked_at(self):
        self.assertEqual(self.compared('--seed', '5')[0], 0)
        status, out = self.compared('--seed', '5', there=3,
                                    source=SEARCH + 'static_assert(BROKEN_AT == 100);')
        self.assertEqual((status, 'a_test with today\'s tests: build at abcdef failed\n' in out),
                         (2, True))
        self.assertIn('static assertion', out)
        self.assertFalse((self.root / 'build/more_seeds/linux-gcc-a_test-at/a_test').exists())
        status, out = self.compared('--seed', '5', source='broken')
        self.assertEqual((status, 'a_test does not build' in out), (2, True))

    def test_the_test_is_registered_there_as_it_is_today(self):
        today = 'x()\nvtr_test(NAME a_test SOURCES a.cpp\n  DEPS a b)\nvtr_test(NAME a_test_2 b)\n'
        new = 'vtr_test(NAME a_test SOURCES a.cpp\n  DEPS a b)'
        for there, then in (('vtr_test(NAME a_test\n  DEPS a)\ny()\n', new + '\ny()\n'),
                            ('vtr_test(NAME a_test_2 c)\n', 'vtr_test(NAME a_test_2 c)\n\n%s\n'
                             % new)):
            self.assertEqual(more_seeds.registered('a_test', today, there), then)
        self.assertEqual(more_seeds.registered('by_a_loop', today, 'z()'), 'z()')

    def test_a_comparison_needs_a_seed_and_a_preset_that_runs_here(self):
        self.assertIn('kvm-x86_64 is not a preset whose programs run here',
                      self.compared('--seed', '5', preset='kvm-x86_64')[1])
        for args in (['a_test', '--at', 'old'], ['a_test', '--seed', '5'],
                     ['a_test', '--at', 'old', '--seed', '5-9'],
                     ['a_test', '--at', 'old', '--seed', '5', '--seeds', '3'],
                     ['a_test', '--at', 'old', '--seed', '5', '--first', '0'],
                     ['a_test', '--at', 'old', '--seed', '5', '--target', 'x']):
            with self.subTest(args), contextlib.redirect_stderr(io.StringIO()) as err, \
                    self.assertRaises(SystemExit):
                more_seeds.main(args)
            self.assertIn('error: ', err.getvalue())

    def test_a_link_that_fails_is_named(self):
        with patch.object(linked.Program, 'link', lambda *_: [CXX, 'nosuch.o']):
            status, out = self.told('plain')
        self.assertEqual((status, 'the copy does not link' in out), (2, True))


if __name__ == '__main__':
    unittest.main()
