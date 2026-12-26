"""tools/usage/careless.py, on examples that are shell scripts with one mistake each. Mutations:
tools/tests/careless_mutations.json."""
import contextlib
import io
from pathlib import Path
import signal
import sys
import tempfile
import time
import unittest
from unittest import mock

TOOLS = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(TOOLS / 'usage'))
import careless  # noqa: E402

USAGE = '[ $# = 2 ] || { echo "usage: copy FROM TO"; exit 1; }\n'
READ = '[ -f "$1" ] && [ -s "$1" ] || { echo "$1 cannot be read"; exit 1; }\n'
SAME = '[ "$1" -ef "$2" ] && { echo "that is the same file"; exit 1; }\n'
COPY = 'cat "$1" > "$2" && echo "$(wc -l < "$1") lines"\n'
FILES = 'printf "a\\nb\\n" > from.txt\n'


class Careless(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name)

    def tries(self, example, driver=FILES + '"$1" from.txt to.txt', status=None):
        """{what was tried: (verdict, the rest of its line)} of an example and its test."""
        program = self.root / 'copy'
        program.write_text('#!/bin/sh\n' + example)
        program.chmod(0o755)
        work = self.root / 'work'
        work.mkdir()
        test = self.root / 'driver.sh'
        test.write_text('cd "%s"\n%s\n' % (work, driver))
        command = ['sh', str(test), str(program), '--status', str(status or 0)]
        with mock.patch.object(careless, 'LIMIT', 1), \
                contextlib.redirect_stdout(io.StringIO()) as out:
            self.bad = careless.example('copy', command, str(self.root), [])
        self.lines = out.getvalue().splitlines()
        return {s[8:36].strip(): (s[2:6].strip(), s[37:]) for s in self.lines
                if s.startswith('  ')}

    def test_a_careful_example_has_no_bad_line(self):
        got = self.tries(USAGE + READ + SAME + COPY)
        self.assertEqual(self.bad, 0)
        self.assertEqual({what: verdict for what, (verdict, _) in got.items()}, {
            'no name': 'ok', 'a directory for from.txt': 'ok', 'an empty from.txt': 'ok',
            'half of from.txt': 'look', 'no file from.txt': 'ok', 'both are from.txt': 'ok',
            'and as ./from.txt': 'ok', 'and by a link': 'ok'})
        self.assertIn('1 lines', got['half of from.txt'][1])
        self.assertEqual(self.lines[0], 'copy from.txt to.txt')

    def test_an_input_that_is_overwritten(self):
        got = self.tries(USAGE + READ + COPY)
        for what in ('both are from.txt', 'and as ./from.txt', 'and by a link'):
            self.assertEqual(got[what][0], 'bad')
            self.assertIn('from.txt changed', got[what][1])
        self.assertEqual(self.bad, 3)

    def test_a_check_of_the_names_alone_misses_a_link(self):
        got = self.tries(USAGE + READ + '[ "$1" = "$2" ] && { echo same; exit 1; }\n' + COPY)
        self.assertEqual(got['both are from.txt'][0], 'ok')
        self.assertEqual(got['and by a link'][0], 'bad')

    def test_a_crash_and_a_failure_that_counts_as_done(self):
        got = self.tries('[ $# = 2 ] || exit 0\n[ -f "$1" ] || kill -SEGV $$\n' + SAME + COPY)
        self.assertEqual(got['no name'][0], 'bad')
        self.assertEqual(got['no file from.txt'][0], 'bad')
        self.assertIn('SIGSEGV', got['a directory for from.txt'][1])

    def test_no_name_means_that_the_usual_file_is_not_there_either(self):
        got = self.tries('f=${1:-from.txt}\n[ -f "$f" ] || { echo "no $f"; exit 1; }\necho ok',
                         FILES + '"$1" from.txt')
        self.assertEqual(got['no name'][0], 'ok')

    def test_a_run_without_an_end(self):
        got = self.tries('[ -s "$1" ] || exec sleep 60\necho read', FILES + '"$1" from.txt')
        self.assertEqual(got['an empty from.txt'][0], 'bad')
        self.assertIn('no end', got['an empty from.txt'][1])
        self.assertEqual(got['no name'][0], 'look') # a server without arguments serves

    def test_a_file_that_is_there_already_can_be_the_output(self):
        got = self.tries(USAGE + READ + SAME + COPY,
                         FILES + 'echo old > to.txt\n"$1" from.txt to.txt')
        self.assertNotIn('an empty to.txt', got)
        self.assertIn('both are from.txt', got)

    def test_a_file_that_the_example_keeps_may_change_but_not_with_a_refusal(self):
        add = '[ "$(head -n 1 "$1")" = a ] && more=c\necho "$more" >> "$1"\necho added\n'
        got = self.tries(add + '[ "$more" ]', FILES + '"$1" from.txt')
        self.assertEqual(got['half of from.txt'][0], 'look')
        self.assertEqual(got['an empty from.txt'][0], 'bad')

    def test_two_files_that_are_only_read_are_no_output(self):
        got = self.tries('cat "$1" "$2"', FILES + 'echo c > "%s/more.txt"\n"$1" from.txt '
                         '"%s/more.txt"' % (self.root, self.root))
        self.assertNotIn('both are from.txt', got)
        self.assertEqual(self.lines[0], 'copy from.txt more.txt')
        self.assertEqual(got['no file more.txt'][0], 'ok')

    def test_standard_input(self):
        got = self.tries('wc -c', FILES + '"$1" < from.txt')
        self.assertEqual(self.lines[0], 'copy < from.txt')
        self.assertEqual(got['half of from.txt'], ('look', 'status 0   2'))
        self.assertEqual(got['an empty from.txt'][0], 'look')

    def test_each_kind_of_command_line_once(self):
        self.tries('cat "$2"; exit 0', FILES + 'for a in lock open open 1 2; do "$1" $a from.txt; '
                   'done')
        self.assertEqual([s for s in self.lines if not s.startswith('  ')],
                         ['copy lock from.txt', 'copy open from.txt', 'copy 1 from.txt'])

    def test_a_command_line_that_failed_is_no_good_one(self):
        self.tries('exit 3', FILES + '"$1" from.txt')
        self.assertIsNone(self.bad)
        self.assertEqual(self.lines, ['copy: its test fails with the stand-in in its place'])

    def test_a_file_that_the_test_shows_refused_is_left_out(self):
        every = 'for f; do [ "$f" != README ] || { echo "$f is none"; exit 3; }; done\n'
        got = self.tries(every + 'cat "$@"', FILES + 'echo x > README\n"$1" from.txt README\n'
                         '[ $? = 3 ]', status=3)
        self.assertEqual(got['no file from.txt'][0], 'ok')
        self.assertNotIn('is none', got['no file from.txt'][1])
        self.assertNotIn('an empty README', got)

    def test_a_command_line_that_fails_here_is_untested(self):
        self.tries('[ "$SERVER" ] || { echo "no server"; exit 1; }\ncat "$1"',
                   FILES + 'SERVER=up "$1" from.txt')
        self.assertIsNone(self.bad)
        self.assertEqual(self.lines[1:], ['  untested: here it ends with status 1: no server'])

    def test_an_example_that_its_driver_kills_does_not_live_on(self):
        self.tries('echo $$ > "%s/pid"\nexec sleep 60' % self.root,
                   FILES + 'setsid "$1" from.txt &\nuntil [ -s "%s/pid" ]; do sleep 0.05; done\n'
                   'kill -9 $!\nwait' % self.root)
        self.assertIsNone(self.bad)
        self.gone((self.root / 'pid').read_text())

    def test_what_a_run_leaves_behind_is_ended(self):
        got = self.tries('sleep 60 &\necho $! >> "%s/pids"\ncat "$1"' % self.root,
                         FILES + '"$1" from.txt')
        self.assertEqual(got['half of from.txt'][0], 'look')
        for pid in (self.root / 'pids').read_text().split():
            self.gone(pid)

    def gone(self, pid):
        """Waits for a process that was killed: its new parent may not have looked yet."""
        for _ in range(200):
            try:
                state = Path('/proc/%s/stat' % pid.strip()).read_text().rsplit(')', 1)[1].split()[0]
            except FileNotFoundError:
                return
            if state == 'Z':
                return
            time.sleep(0.05)
        self.fail('process %s still runs' % pid)

    def test_a_path_that_leads_elsewhere_is_never_written(self):
        got = self.tries(USAGE + READ + SAME + COPY, FILES + '"$1" from.txt "%s/to.txt"\n'
                         'echo precious > "%s/to.txt"' % (self.root, self.root))
        self.assertEqual(self.lines[0], 'copy from.txt to.txt')
        self.assertEqual(got['half of from.txt'][0], 'look')
        self.assertEqual((self.root / 'to.txt').read_text(), 'precious\n')

    def test_each_input_is_tried_as_the_output(self):
        got = self.tries('[ "$1" -ef "$3" ] && { echo same; exit 1; }\ncat "$1" "$2" > new; '
                         'mv new "$3"', FILES + 'echo c > b.txt\n"$1" from.txt b.txt to.txt')
        self.assertEqual(got['both are from.txt'][0], 'ok')
        self.assertEqual(got['both are b.txt'][0], 'bad')

    def test_an_old_output_that_a_refusal_has_emptied(self):
        got = self.tries(USAGE + SAME + ': > "$2"\n' + READ + COPY,
                         FILES + 'echo old > to.txt\n"$1" from.txt to.txt')
        self.assertEqual(got['no file from.txt'][0], 'bad')
        self.assertIn('to.txt changed', got['no file from.txt'][1])
        self.assertEqual(got['as in its test'][0], 'look')

    def test_two_files_of_one_name(self):
        self.tries('cat "$1" "$2"', FILES + 'mkdir "%s/a" "%s/b"\necho 1 > "%s/a/x"\n'
                   'echo 2 > "%s/b/x"\n"$1" "%s/a/x" "%s/b/x"' % ((self.root,) * 6))
        self.assertEqual(self.lines[0], 'copy x 2-x')

    def test_output_without_an_end(self):
        with mock.patch.object(careless, 'WRITTEN', 1 << 20), \
                mock.patch.object(careless, 'LIMIT', 30):
            careless_run = careless.run({'files': self.files(), 'inputs': [], 'outputs': [],
                                         'program': 'head'},
                                        ('', '', ['-c', '3000000', '/dev/zero'], None, None), [])
        self.assertEqual(careless_run[0], -signal.SIGXFSZ)

    def files(self):
        (self.root / 'files').mkdir()
        return self.root / 'files'

    def test_kinds_that_are_not_tried_are_counted(self):
        self.tries('cat "$2"', FILES + 'for a in a b c d e f; do "$1" $a from.txt; done')
        self.assertEqual(self.lines[0], 'copy: 2 more kinds of command line are not tried')

    def test_a_refusal_says_why(self):
        self.assertEqual(careless.verdict('missing', 1, [], True, ''), 'bad')
        self.assertEqual(careless.verdict('missing', 1, [], True, 'std::bad_alloc'), 'bad')
        self.assertEqual(careless.verdict('missing', 1, [], True, 'no such file'), 'ok')
        self.assertEqual(careless.verdict('missing', -6, [], True, 'no such file'), 'bad')
        self.assertEqual(careless.verdict('missing', 1, [], True, 'ERROR: AddressSanitizer: x'),
                         'bad')

    def test_a_program_that_is_not_built_is_no_pass(self):
        with contextlib.redirect_stdout(io.StringIO()) as out:
            self.assertEqual(careless.example('x', ['sh', '/nowhere/x'], '.', []), 1)
        self.assertIn('not built', out.getvalue())


if __name__ == '__main__':
    unittest.main()
