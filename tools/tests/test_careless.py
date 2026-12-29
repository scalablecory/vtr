"""tools/usage/careless.py, on examples that are shell scripts with one mistake each. Mutations:
tools/tests/careless_mutations.json."""
import contextlib
import io
import os
from pathlib import Path
import re
import shutil
import signal
import subprocess
import sys
import tempfile
import time
import unittest
from unittest import mock

TOOLS = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(TOOLS / 'usage'))
import careless  # noqa: E402
import careless_examples  # noqa: E402
from careless_examples import Example  # noqa: E402
import careless_trials  # noqa: E402

USAGE = '[ $# = 2 ] || { echo "usage: copy FROM TO"; exit 1; }\n'
READ = '[ -f "$1" ] && [ -s "$1" ] || { echo "$1 cannot be read"; exit 1; }\n'
SAME = '[ "$1" -ef "$2" ] && { echo "that is the same file"; exit 1; }\n'
COPY = ('cat "$1" > "$2" || { rm -f "$2"; echo "$2 cannot be written"; exit 1; }\n'
        'echo "$(wc -l < "$1") lines"\n')
FILES = 'printf "a\\nb\\n" > from.txt\n'


class Careless(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name)

    def tries(self, example, driver=FILES + '"$1" from.txt to.txt', status=None, prefix=(),
              known=None):
        """{what was tried: (verdict, the rest of its line)} of an example and its test."""
        program = self.root / 'copy'
        program.write_text('#!/bin/sh\n' + example)
        program.chmod(0o755)
        work = self.root / 'work'
        work.mkdir()
        test = self.root / 'driver.sh'
        test.write_text('cd "%s"\n%s\n' % (work, driver))
        command = ['sh', str(test), str(program), '--status', str(status or 0)]
        with mock.patch.object(careless_trials, 'LIMIT', 1), \
                contextlib.redirect_stdout(io.StringIO()) as out:
            self.bad, self.untried, self.still = careless.example(
                'copy', command, str(self.root), prefix, known)
        self.lines = out.getvalue().splitlines()
        return {s[8:36].strip(): (s[2:6].strip(), s[37:]) for s in self.lines
                if s.startswith('  ')}

    def test_a_careful_example_has_no_bad_line(self):
        got = self.tries(USAGE + READ + SAME + COPY)
        self.assertEqual(self.bad, 0)
        self.assertEqual({what: verdict for what, (verdict, _) in got.items()}, {
            'no name': 'ok', 'a directory for from.txt': 'ok', 'an empty from.txt': 'ok',
            'half of from.txt': 'look', 'no file from.txt': 'ok', 'no folder for to.txt': 'ok',
            'both are from.txt': 'ok',
            'and as ./from.txt': 'ok', 'and by a link': 'ok', 'all by ./': 'ok',
            'all in another folder': 'ok', 'a word too many': 'ok', 'output to /dev/full': 'ok',
            'the same again': 'ok', 'a full disk': 'ok', 'again after a full disk': 'ok'})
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
        got = self.tries('[ $# = 2 ] || exit 0\n[ -f "$1" ] || { echo hm; kill -SEGV $$; }\n' +
                         SAME + COPY)
        self.assertEqual(got['a directory for from.txt'][0], 'bad')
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
        self.assertEqual(got['no name'][0], 'look')  # a server without arguments serves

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
        self.assertEqual(self.untried, [('copy', 'its test fails with the stand-in in its place')])

    def test_a_file_of_its_own_alone(self):
        got = self.tries('echo 12345678 > made.txt; echo done', '"$1"')
        self.assertEqual(got['a full disk'][0], 'bad')
        self.assertEqual(self.lines[0], 'copy')

    def test_a_test_that_shows_no_good_command_line(self):
        self.tries('exit 3', FILES + '"$1" from.txt || true')
        self.assertEqual((self.bad, self.untried),
                         (None, [('copy', 'its test shows no command line that succeeds')]))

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
        self.assertEqual(self.untried,
                         [('copy from.txt', 'here it ends with status 1: no server')])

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
        with mock.patch.object(careless_trials, 'WRITTEN', 1 << 20), \
                mock.patch.object(careless_trials, 'LIMIT', 30):
            result = self.runs(['head', '-c', '3000000', '/dev/zero'])
        self.assertEqual(result.status, -signal.SIGXFSZ)

    def runs(self, words, prefix=(), **trial):
        """One run of a command, without an example or a test."""
        (self.root / 'files').mkdir()
        line = {'files': self.root / 'files', 'inputs': [], 'outputs': [], 'program': words[0]}
        return careless_trials.run(line, careless.Trial('', '', words[1:], **trial), prefix)

    # What is written, and where.

    def test_lost_output(self):
        got = self.tries('cat "$1" 2> /dev/null\nexit 0', FILES + '"$1" from.txt')
        self.assertEqual(got['output to /dev/full'][0], 'bad')

    def test_lost_words_beside_a_file(self):
        got = self.tries(USAGE + READ + SAME + COPY + 'exit 0')
        self.assertEqual(got['output to /dev/full'][0], 'look')

    def test_a_full_disk_that_counts_as_done(self):
        got = self.tries(USAGE + READ + SAME + 'cat "$1" > "$2" 2> /dev/null\necho done')
        self.assertEqual(got['a full disk'][:2], ('bad', 'status 0  to.txt lost done'))

    def test_a_full_disk_that_counts_as_done_without_a_file(self):
        got = self.tries(USAGE + READ + SAME +
                         'cat "$1" > "$2" 2> /dev/null || rm "$2"\necho done')
        self.assertEqual(got['a full disk'][:2], ('bad', 'status 0  to.txt lost done'))

    def test_a_full_disk_fails_the_write_and_ends_nobody(self):
        got = self.tries(USAGE + READ + SAME + 'a=$(cat "$1")\n'
                         'echo "$a" 2> /dev/null > "$2" || { rm "$2"; echo full; exit 1; }')
        self.assertEqual(got['a full disk'], ('ok', 'status 1   full'))

    def test_a_full_disk_that_leaves_half_a_file(self):
        half = 'cat "$1" > "$2" 2> /dev/null || { echo "the disk is full"; exit 1; }\necho done'
        got = self.tries(USAGE + READ + SAME + half)
        self.assertEqual(got['a full disk'], ('bad', 'status 1  to.txt left the disk is full'))

    def test_a_full_disk_that_leaves_a_file_of_its_own(self):
        got = self.tries(USAGE + READ + SAME + 'cat "$1" 2> /dev/null > "$2.tmp" ||\n'
                         '{ echo full; exit 1; }\n'
                         'mv "$2.tmp" "$2"')
        self.assertEqual(got['a full disk'], ('bad', 'status 1  to.txt.tmp left full'))

    def test_a_full_disk_that_leaves_a_part_by_its_name(self):
        def half(says):
            return (USAGE + READ + SAME + 'cat "$1" 2> /dev/null > "$2.part" ||\n'
                    '{ %s exit 1; }\nmv "$2.part" "$2"' % says)
        got = self.tries(half('echo full;'))
        self.assertEqual(got['a full disk'], ('look', 'status 1  to.txt.part left full'))
        shutil.rmtree(self.root / 'work')
        self.assertEqual(self.tries(half(''))['a full disk'][0], 'bad')

    def test_a_full_disk_where_an_old_output_lies(self):
        got = self.tries(USAGE + READ + SAME + 'cat "$1" > "$2" 2> /dev/null\necho done',
                         'cp "%s" from.txt; cp from.txt to.txt\n"$1" from.txt to.txt'
                         % self.text())
        self.assertEqual(got['a full disk'][0], 'bad')
        self.assertNotIn('an empty to.txt', got)  # written with the same bytes, it is an output
        self.assertEqual(got['output to /dev/full'][0], 'ok')

    def text(self):
        path = self.root / 'text'
        path.write_text('a\nb\n')
        return path

    def test_a_refusal_that_leaves_what_it_began(self):
        got = self.tries(USAGE + READ + SAME + COPY +
                         '[ "$(tail -n 1 "$1")" = b ] || { echo "cut off"; exit 1; }')
        self.assertEqual(got['half of from.txt'], ('look', 'status 1  to.txt left cut off'))

    def test_an_output_that_cannot_be_opened(self):
        got = self.tries(USAGE + READ + SAME + 'cat "$1" > "$2" 2> /dev/null; exit 0')
        self.assertEqual(got['no folder for to.txt'][0], 'bad')

    def test_an_output_in_the_wrong_place(self):
        got = self.tries(USAGE + READ + SAME + 'cat "$1" > "$(basename "$2")"')
        self.assertEqual(got['all in another folder'][0], 'bad')
        self.assertEqual(got['all by ./'][0], 'ok')

    def test_a_file_that_goes_with_its_input_to_another_folder(self):
        got = self.tries('cat "$1.key" && cat "$1"', FILES + 'echo k > from.txt.key\n"$1" from.txt')
        self.assertEqual(got['all in another folder'][0], 'ok')

    def test_an_output_that_grows_with_each_run(self):
        got = self.tries(USAGE + READ + SAME + 'cat "$1" >> "$2"')
        self.assertEqual(got['the same again'][0], 'look')

    def test_an_image_that_does_not_grow_has_its_room(self):
        got = self.tries('[ -f "$2" ] || { echo "no image"; exit 1; }\n'
                         'printf x | dd of="$2" conv=notrunc 2> /dev/null; cat "$1"',
                         FILES + 'echo old > to.txt\n"$1" from.txt to.txt')
        self.assertNotIn('a full disk', got)

    def test_a_failure_that_is_in_the_way_of_the_next_try(self):
        got = self.tries(USAGE + READ + SAME + '[ ! -e lock ] || { echo locked; exit 1; }\n'
                         'touch lock\n' + COPY + 'rm lock')
        self.assertEqual(got['a full disk'][0], 'ok')
        self.assertEqual(got['again after a full disk'], ('bad', 'status 1   locked'))
        self.assertEqual(got['the same again'][0], 'ok')

    def test_a_second_time_without_a_word(self):
        got = self.tries('[ ! -e "$2" ] || exit 1\n' + COPY)
        self.assertEqual(got['the same again'][0], 'bad')

    # Files that nobody named.

    KEY = '[ -e key ] || echo secret-secret > key || { rm -f key; echo full; exit 1; }\n'

    def test_a_key_of_its_own_that_is_not_looked_at(self):
        got = self.tries(self.KEY + 'cat key > /dev/null 2>&1\ncat "$1"', FILES + '"$1" from.txt')
        self.assertEqual(got['a directory for its key'][0], 'bad')
        self.assertEqual(got['its key empty'][0], 'look')
        self.assertEqual(got['half of its key'][0], 'look')
        self.assertEqual(got['its key for from.txt'], ('look', 'status 0   secret-secret'))

    def test_a_key_that_is_made_anew_when_it_is_empty(self):
        got = self.tries('[ -s key ] || echo secret-secret > key\ncat key "$1"',
                         FILES + '"$1" from.txt')
        self.assertEqual(got['its key empty'][0], 'bad')
        self.assertIn('key changed', got['its key empty'][1])

    def test_a_file_that_it_finds_by_itself(self):
        got = self.tries('cat settings > /dev/null 2>&1\ncat "$1"',
                         FILES + 'echo fast > settings\n"$1" from.txt')
        self.assertEqual(got['a directory for its settings'][0], 'bad')
        self.assertEqual([w for w in got if 'from.txt.' in w], [])

    def test_files_that_it_makes_for_itself(self):
        got = self.tries('cat "$1" > new && mv new "$1.out"\ncat "$1" > report\necho done',
                         FILES + '"$1" from.txt')
        self.assertEqual(got["another's new"], ('look', 'status 0  new changed done'))
        self.assertEqual(got["another's report"], ('look', 'status 0  report changed done'))
        self.assertEqual(got["another's from.txt.out"][0], 'look')
        self.assertNotIn("another's from.txt", got)

    def test_an_input_by_the_name_of_a_file_that_it_makes(self):
        got = self.tries(USAGE + READ + SAME + ': > "$2.part"; cat "$1" >> "$2.part"\n'
                         'mv "$2.part" "$2"')
        self.assertEqual(got['from.txt is to.txt.part'][0], 'bad')
        self.assertIn('to.txt.part changed', got['from.txt is to.txt.part'][1])

    def test_a_file_whose_name_is_another_one_each_time(self):
        got = self.tries('cat "$1" > drawn.$$ && cat "$1" > same\nmv drawn.$$ out; rm same',
                         FILES + '"$1" from.txt')
        self.assertIn("another's same", got)
        self.assertIn('from.txt is same', got)
        self.assertEqual([one for one in got if 'drawn' in one], [])

    def test_a_key_that_was_there_before_and_is_made_anew(self):
        got = self.tries('[ "$(wc -c < key)" -ge 10 ] || echo fresh > key\ncat "$1"',
                         FILES + 'echo secret-secret > key\n"$1" from.txt')
        self.assertEqual(got['half of its key'][0], 'bad')
        self.assertIn('key changed', got['half of its key'][1])

    def test_a_count_that_it_writes_each_time(self):
        got = self.tries('n=$(cat count 2> /dev/null)\n'
                         '[ "$n" ] || { [ -e count ] && kill -SEGV $$; n=0; }\n'
                         'echo $((n + 1)) > count; echo "$n"; cat "$1"',
                         FILES + '"$1" from.txt')
        self.assertIn('SIGSEGV', got['its count empty'][1])
        self.assertEqual(got['its count for from.txt'][0], 'look')

    def test_a_refusal_to_write_over_somebody_elses(self):
        got = self.tries('[ ! -e report ] || { echo "a report is there"; exit 1; }\n'
                         'cat "$1" > report', FILES + '"$1" from.txt')
        self.assertEqual(got["another's report"][0], 'ok')

    # Standard input.

    PIPE = FILES + 'cat from.txt | "$1"'

    def test_a_pipe_is_noted_and_comes_again(self):
        got = self.tries('[ -p /dev/stdin ] || { echo "no pipe"; exit 1; }\ncat', self.PIPE)
        self.assertEqual(self.lines[0], 'copy < what-came')
        self.assertEqual(got['half of what-came'], ('look', 'status 0   a'))
        self.assertEqual(got['an empty what-came'][0], 'look')
        self.assertEqual(got['in two pieces'], ('ok', 'status 0   b'))
        self.assertNotIn('a directory for what-came', got)

    def test_the_first_piece_taken_for_all(self):
        got = self.tries('dd bs=4096 count=1 2> /dev/null', self.PIPE)
        self.assertEqual(got['in two pieces'], ('bad', 'status 0   a'))

    def test_the_first_piece_in_a_file(self):
        got = self.tries('sleep 0.2; dd bs=4096 count=1 of="$1" 2> /dev/null; echo done',
                         FILES + 'cat from.txt | "$1" to.txt')
        self.assertEqual(got['in two pieces'], ('bad', 'status 0   done'))

    def test_a_last_line_that_a_file_lacks(self):
        got = self.tries('while read -r a; do echo "$a"; done > "$1"; echo done',
                         FILES + 'cat from.txt | "$1" to.txt')
        self.assertEqual(got['no last line end'][0], 'look')

    def test_the_time_of_day_is_no_difference(self):
        with mock.patch.object(careless, 'CLOCK', 0.01):
            got = self.tries('cat; n=$(cat "%s/n"); echo "$((n / 3))"; echo $((n + 1)) > "%s/n"'
                             % (self.root, self.root),
                             FILES + 'echo -1 > "%s/n"; cat from.txt | "$1"' % self.root)
        self.assertEqual(got['in two pieces'][0], 'look')

    def test_standard_input_from_a_file_without_a_name(self):
        got = self.tries('cat', 'exec 3<> t; printf "a\\nb\\n" >&3; exec 3< t; rm t; "$1" <&3')
        self.assertEqual(self.lines[0], 'copy < what-came')
        self.assertEqual(got['half of what-came'], ('look', 'status 0   a'))

    def test_what_changes_each_time_is_not_compared(self):
        got = self.tries('cat\ndate +%N', self.PIPE)
        self.assertNotIn('in two pieces', got)

    def test_a_long_line(self):
        got = self.tries('[ "$(wc -c)" -lt 5000 ] || kill -SEGV $$\necho ok', self.PIPE)
        self.assertEqual(got['a line of 5000 characters'][0], 'bad')
        self.assertEqual(got['no last line end'][0], 'ok')

    def test_a_last_line_without_its_end(self):
        got = self.tries('while read -r a; do echo "$a"; done', self.PIPE)
        self.assertEqual(got['no last line end'], ('look', 'status 0   a'))

    def test_an_example_that_reads_no_more(self):
        self.tries('head -c 1 > /dev/null; echo enough', 'yes | head -c 1000000 | "$1"')
        self.assertEqual((self.bad, self.lines[0]), (0, 'copy < what-came'))

    # Words and paths.

    def test_words(self):
        got = self.tries('n=${2%%[,x]*}\nhead -n "$n" "$1"', FILES + '"$1" from.txt 1')
        self.assertEqual(got['"1,5" for 1'][0], 'bad')
        self.assertEqual(got['"1x" for 1'][0], 'bad')
        self.assertEqual(got['"" for 1'][0], 'ok')
        self.assertEqual(got['a word too many'][0], 'look')
        self.assertNotIn('"" for from.txt', got)

    def test_a_number_that_makes_a_difference(self):
        got = self.tries('cat "$1"; echo "$2"', FILES + '"$1" from.txt -2.5 --v3 2026-12-24')
        self.assertEqual(got['"-2.5,5" for -2.5'][0], 'look')
        self.assertEqual(got['"--v3x" for --v3'][0], 'bad')
        self.assertNotIn('"2026-12-24,5" for 2026-12-24', got)
        self.assertNotIn('"" for --v3', got)

    def test_a_number_that_is_text_in_the_output(self):
        got = self.tries('{ cat "$1"; echo "$3"; } > "$2"; echo done',
                         FILES + '"$1" from.txt to.txt 2024')
        self.assertEqual(got['"2024x" for 2024'][0], 'look')

    def test_each_option_is_a_kind(self):
        self.tries('cat "$2"', FILES + '"$1" --encode from.txt; "$1" --decode from.txt')
        self.assertEqual([s for s in self.lines if not s.startswith('  ')],
                         ['copy --encode from.txt', 'copy --decode from.txt'])

    def test_a_link_whose_place_is_taken(self):
        got = self.tries(USAGE + READ + 'cat "$1" > new && mv new "$2"')
        self.assertEqual(got['and by a link'][0], 'look')

    def test_a_status_above_128_is_no_signal(self):
        self.assertEqual(careless_trials.signaled(130, b'from.txt is empty\n'),
                         (130, b'from.txt is empty\n'))
        self.assertEqual(careless_trials.signaled(250, b''), (250, b''))
        self.assertEqual(careless_trials.signaled(134, b'what\nAborted\n'), (-6, b'what'))

    def test_a_directory_that_is_empty_is_there(self):
        got = self.tries('cat "$1" > out/x', FILES + 'mkdir out\n"$1" from.txt')
        self.assertIn('half of from.txt', got)

    def test_too_much_beside_the_input_is_said(self):
        with mock.patch.dict('os.environ', {'PYTHONPATH': ''}):
            self.tries('cat big "$1"', FILES + 'truncate -s 65M big\n"$1" from.txt')
        self.assertIn('more than 64 MiB', self.lines[1])

    def test_words_alone(self):
        got = self.tries('echo "$1"', '"$1" hello')
        self.assertEqual(self.lines[0], 'copy hello')
        self.assertEqual(sorted(got), ['"" for hello', 'a word too many', 'output to /dev/full',
                                       'the same again'])

    def test_a_path_with_a_folder(self):
        got = self.tries('case "$1" in */*) echo "no folders"; exit 1;; esac\ncat "$1"',
                         FILES + '"$1" from.txt')
        self.assertEqual(got['all by ./'][0], 'bad')
        self.assertEqual(got['all in another folder'][0], 'bad')

    def test_a_folder_is_no_output(self):
        got = self.tries('cat "$1"', FILES + 'mkdir d\n"$1" from.txt d')
        self.assertNotIn('no folder for d', got)

    def test_a_test_that_fails_with_the_stand_in_is_named(self):
        self.tries('cat "$1"', FILES + '"$1" from.txt; exit 3')
        self.assertEqual(self.lines[0], 'copy: its test fails with the stand-in in its place')
        self.assertEqual(self.bad, 0)
        self.assertIn('perhaps not all of it was seen', self.untried[0][1])

    # What a run may touch, and what it leaves.

    def test_a_cage(self):
        prefix = careless_trials.alone()
        if not prefix:
            self.skipTest('no namespaces here')
        outside = self.root / 'outside'
        mark = 'cage-%s' % self.root
        with mock.patch.dict('os.environ', {careless_trials.MARK: mark}):
            result = self.runs(
                ['sh', '-c', 'echo x > "%s"\necho y > inside\nreadlink /proc/self/ns/net\n'
                 'setsid sh -c \'echo z > "$HOME/z"; exec sleep 60\' &\n'
                 'until [ -s "$HOME/z" ]; do sleep 0.01; done; kill -ABRT $$' % outside], prefix)
        self.assertEqual(careless_trials.left_running(mark), [])
        self.assertIn('net:[', result.said)
        self.assertNotIn(os.readlink('/proc/self/ns/net'), result.said)
        self.assertFalse(outside.exists())
        self.assertEqual({n: size for n, (size, _) in result.files.items()}, {'inside': 2})
        self.assertEqual(result.status, -signal.SIGABRT)
        self.assertIn('Read-only', result.said)
        self.assertNotIn('Aborted', result.said)

    def test_a_server_and_its_client_in_one_program(self):
        prefix = careless_trials.alone()
        if not prefix:
            self.skipTest('no namespaces here')
        asks = ('import socket; s = socket.create_server(("127.0.0.1", 0)); '
                'socket.create_connection(s.getsockname()); print("connected")')
        self.assertIn('connected', self.runs([sys.executable, '-c', asks], prefix).said)

    def test_the_test_itself_leaves_nothing_behind(self):
        prefix = careless_trials.alone()
        if not prefix:
            self.skipTest('no namespaces here')
        self.tries('cat "$1"', FILES + '"$1" from.txt; echo "$HOME" > "%s/home"\n'
                   'setsid env -i sh -c \'while sleep 0.05; do echo x >> "%s/lives"; done\' &\n'
                   'until [ -s "%s/lives" ]; do sleep 0.05; done' % ((self.root,) * 3),
                   prefix=prefix)
        self.assertEqual(self.bad, 0)
        self.assertNotEqual((self.root / 'home').read_text().strip(), str(Path.home()))
        size = (self.root / 'lives').stat().st_size
        time.sleep(0.3)
        self.assertEqual((self.root / 'lives').stat().st_size, size)

    def test_what_still_runs_at_the_end_is_ended(self):
        with mock.patch.dict('os.environ', {careless_trials.MARK: 'test-%s' % self.root}):
            process = subprocess.Popen(['sleep', '60'], start_new_session=True)
        self.addCleanup(process.wait)
        self.addCleanup(process.kill)
        environment = Path('/proc/%d/environ' % process.pid)
        for _ in range(200):  # Popen can return before the kernel shows the new program's
            if environment.read_bytes():
                break
            time.sleep(0.05)
        self.assertEqual(careless_trials.left_running('test-%s' % self.root), ['sleep'])
        self.assertEqual(process.wait(timeout=10), -signal.SIGKILL)
        self.assertEqual(careless_trials.left_running('test-%s' % self.root), [])

    def test_a_whole_run(self):
        program = self.root / 'copy'
        program.write_text('#!/bin/sh\ncat "$1"\n')
        program.chmod(0o755)
        (self.root / 'from.txt').write_text('a\n')
        silent = self.root / 'silent'
        silent.write_text('#!/bin/sh\necho a story\n')
        silent.chmod(0o755)
        self.known = {'copy': Example([str(program), 'from.txt'], str(self.root), ('copy_it',),
                                      ('makes',), frozenset(['a/examples/copy.cpp']), 'a'),
                      'none': Example(['sh', '-c', 'exit 1', 'none'], str(self.root), ('none',),
                                      (), frozenset(['b/examples/none.cpp']), 'x/b'),
                      'silent': Example([str(silent)], str(self.root), ('silent',), (),
                                        frozenset(['b/examples/silent.cpp']), 'x/b')}
        status, said = self.whole(['copy'])
        self.assertEqual(status, 0)
        self.assertIn('  look  half of from.txt', said)
        self.assertNotIn('not tried', said)
        self.assertRegex(said, r'\ncareless: 0 bad; 1 of 1 example\(s\) tried, in \d+ s\n$')
        self.build.assert_called_once_with('linux-gcc', {'copy_it', 'its_maker'})
        self.inputs.assert_called_once_with('linux-gcc', ['makes'])
        status, said = self.whole(['silent', 'unknown'])
        self.assertEqual(status, 1)
        self.assertIn('not tried:\n  unknown: no test unknown_runs in linux-gcc, nor a component '
                      'of that name with an example\n', said)
        with mock.patch.object(careless, 'left_running', return_value=['sleep']):
            status, said = self.whole(['copy'], failed=['makes'])
        self.assertEqual(status, 1)
        self.assertIn('  copy: makes fails, which makes its input\n', said)
        self.assertIn('still running at the end, and ended now: sleep', said)

        # What cannot be tried fails a run that names it, and no run of a component.
        failing = '  none: its test runs no program of that name\n'
        for words, expected in ((['none'], 1), (['none', 'copy'], 1), (['b'], 0),
                                (['--component', 'b'], 0)):
            status, said = self.whole(words)
            self.assertEqual(status, expected)
            if words == ['b']:
                self.build.assert_called_once_with('linux-gcc', {'none', 'silent'})
                self.assertTrue(said.startswith(
                    'careless: b is a component: its 2 example(s), none silent\n'))
            self.assertIn(failing, said)
            if words == ['none']:
                self.assertRegex(said, r'\ncareless: nothing was tried: none of 1 example\(s\), '
                                 r'for the reasons above, in \d+ s\n\Z')
        self.assertTrue(said.startswith('not tried:\n'))
        self.assertRegex(said, r'  1 command line\(s\), each one that takes no word and no input, '
                         r'and writes no file: .*\ncareless: nothing was tried: none of 2 '
                         r'example\(s\), for the reasons above; 1 take\(s\) no word and no input, ')
        self.build.assert_called_once_with('linux-gcc', {'none', 'silent'})
        status, said = self.whole(['--component', 'b', '--since', 'then'])
        self.assertEqual(status, 0)
        self.assertRegex(
            said, r'\Acareless: nothing was tried: no example was chosen, in \d+ s\n\Z')
        self.changed.assert_called_once_with('then')
        status, said = self.whole(['--all'])
        self.assertIn('  board other: no test runs these 2 in linux-gcc\n', said)
        self.assertIn('1 of 3 example(s) tried; 1 take(s) no word and no input, in ', said)
        self.assertEqual(self.whole(['silent'])[0], 0)
        self.build.side_effect = careless_examples.Unready('a mutation run')
        with contextlib.redirect_stdout(io.StringIO()) as out:
            self.assertEqual(careless.main(['copy']), 2)
        self.assertEqual(out.getvalue(), 'careless: nothing was tried: a mutation run\n')

    def whole(self, words, failed=()):
        """A run over self.known, nothing of which is built: (its status, what it said)."""
        there = frozenset(['a/examples/copy.cpp', 'b/examples/none.cpp', 'c/examples/board.cpp',
                           'c/examples/other.cpp'])
        targets = {'makes': ('its_maker',)}
        for name, stands_for in (
                ('of_preset', mock.Mock(return_value=(self.known, targets))),
                ('sources', mock.Mock(return_value=there)), ('build', mock.Mock()),
                ('make_inputs', mock.Mock(return_value=list(failed))),
                ('changed_since', mock.Mock(return_value=frozenset(['b/README.md'])))):
            patched = mock.patch.object(careless_examples, name, stands_for)
            patched.start()
            self.addCleanup(patched.stop)
        self.build, self.inputs = careless_examples.build, careless_examples.make_inputs
        self.changed = careless_examples.changed_since
        with contextlib.redirect_stdout(io.StringIO()) as out:
            return careless.main(words), out.getvalue()

    def test_one_way_to_say_which(self):
        for words in ([], ['copy', '--all'], ['--component', 'a', '--all'],
                      ['copy', '--since', 'x']):
            with contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit) as end, \
                    mock.patch.object(careless_examples, 'of_preset', side_effect=AssertionError):
                careless.main(words)
            self.assertEqual(end.exception.code, 2)

    def test_kinds_that_are_not_tried_are_named(self):
        self.tries('cat "$2"', FILES + 'for a in a b c d e f; do "$1" $a from.txt; done')
        self.assertEqual(self.untried, [
            ('copy %s from.txt' % a, 'after 4 other kinds of command line') for a in 'ef'])

    def test_a_refusal_says_why(self):
        trial = careless.Trial('', 'missing', [])
        good = careless.Good(b'', {}, set(), set(), None, True, True)
        for status, said, expected in ((1, '', 'bad'), (1, 'std::bad_alloc', 'bad'),
                                       (1, 'no such file', 'ok'), (-6, 'no such file', 'bad'),
                                       (1, 'ERROR: AddressSanitizer: x', 'bad')):
            result = careless_trials.Result(status, [], said, b'', {}, set(), set(), {})
            self.assertEqual(careless.verdict(trial, result, good, {'changes': [], 'outputs': []}),
                             expected, said)

    def test_a_test_that_runs_no_such_program(self):
        self.assertEqual(careless.example('x', ['sh', '/nowhere/x'], '.', []),
                         (None, [('x', 'its test runs no program of that name')], set()))

    def test_a_known_fault_is_open_and_not_counted(self):
        got = self.tries('echo "$1"; exit 0', '"$1" hello',
                         known={'output to /dev/full': 'why', 'the same again': 'why'})
        self.assertEqual(got['output to /dev/full'][0], 'open')
        self.assertEqual((self.bad, self.still), (0, {'output to /dev/full'}))
        self.assertEqual(got['the same again'][0], 'ok')

    def test_an_unknown_fault_of_an_example_with_a_known_one(self):
        got = self.tries('echo "$1"; exit 0', '"$1" hello', known={'the same again': 'why'})
        self.assertEqual((got['output to /dev/full'][0], self.bad, self.still), ('bad', 1, set()))

    def test_which_output_is_lost(self):
        silent = 'cat "$1" > "$2"; echo "$1"; exit 0\n'
        got = self.tries(silent, 'printf "a%.0s" $(seq 5000) > from.txt\n"$1" from.txt to.txt')
        self.assertEqual(got['a full disk'][0], 'bad')
        self.assertIn('to.txt lost', got['a full disk'][1])
        self.assertIn('stdout lost', got['output to /dev/full'][1])
        self.assertNotIn('lost', got['the same again'][1])

    def test_no_file_is_called_lost_after_a_refusal(self):
        good = careless.Good(b'', {'a': (2, 1), 'b': (3, 1)}, set(), set(), None, True, True)
        trial = careless.Trial('', 'limit', [])
        other = careless.Trial('', 'again', [])  # a disk with room, where a file may differ
        changed = careless_trials.Result(0, [], '', b'', {}, set(), set(), {})
        self.assertEqual(careless.lost(other, changed, good), [])
        for status, expected in ((0, ['a']), (1, []), (None, [])):
            result = careless_trials.Result(status, [], '', b'', {}, set(), set(),
                                            {'a': (1, 9), 'b': (3, 1)})
            self.assertEqual(careless.lost(trial, result, good), expected)

    def test_bytes_that_are_no_text(self):
        self.tries(r"printf 'x\000y\033[1m\n'; exit 0", '"$1" a')
        line = next(s for s in self.lines if 'the same again' in s)
        self.assertTrue(line.endswith(r'x\x00y\x1b[1m'), line)
        self.assertEqual(careless.escaped('é \udcff\n'), r'é \udcff\n')

    def report(self, words, known, bad='', seconds=None):
        """A run over two examples, `slow` after `copy`, with a list of known faults."""
        def of(job):
            if job[0] == 'slow':
                time.sleep(5)
            return ('copy a\n  look  half\n' + bad, (bad.count('  bad '), [('copy b', 'why')],
                                                      {t for t in job[4] if t == 'still'}))
        self.known = {n: Example(['x'], '.', directory='x/b') for n in ('copy', 'slow')}
        with mock.patch.object(careless, 'in_turn', of), \
                mock.patch.object(careless.careless_report, 'load_known', return_value=known):
            return self.whole(words + (['--seconds', str(seconds)] if seconds else []))

    def test_the_bad_lines_alone(self):
        status, said = self.report(['copy', '--bad'], {}, '  bad   empty\n  bad   full\n')
        self.assertEqual(status, 1)
        self.assertRegex(said, r'^copy a\n  bad   empty\n  bad   full\n'
                         r'careless: 2 bad; 1 of 1 .*\n$')
        status, said = self.report(['copy', '--bad'], {})
        self.assertEqual(status, 0)
        self.assertRegex(said, r'^careless: 0 bad; 1 of 1 .*\n$')

    def test_known_faults_and_repaired_ones(self):
        status, said = self.report(['copy'], {'copy': {'still': 'why'}, 'other': {'x': 'why'}})
        self.assertEqual(status, 0)
        self.assertIn('0 bad, and 1 known (careless_known.json); 1 of 1', said)
        status, said = self.report(['copy'], {'copy': {'still': 'why', 'gone': 'why'}})
        self.assertEqual(status, 1)
        self.assertIn('no longer bad, so take it out of careless_known.json: copy: gone\n', said)

    def test_what_no_time_was_left_for(self):
        for words, expected in ((['--component', 'b', '--bad'], 0), (['copy', 'slow'], 1)):
            began = time.monotonic()
            with mock.patch.object(careless, 'left_running', side_effect=[['x'], ['x'], [], []]):
                status, said = self.report(words, {'slow': {'still': 'why'}}, seconds=0.5)
            self.assertNotIn('still running', said)  # what the limit ended is no fault
            self.assertLess(time.monotonic() - began, 4)
            self.assertEqual(status, expected)
            self.assertIn('careless: not tried, no time was left after 0.5 s: slow\n', said)
            self.assertIn('1 of 2 example(s) tried', said)
            self.assertNotIn('no longer bad', said)

    def test_a_run_far_over_its_limit_says_what_took_the_time(self):
        def choose(*_):
            time.sleep(1)
            return ['copy'], []
        for over, expected in ((60, False), (0.2, True)):
            with mock.patch.object(careless, 'OVER', over), \
                    mock.patch.object(careless, 'choose', choose):
                said = self.report(['copy'], {}, seconds=0.5)[1]
            self.assertEqual(bool(re.search(
                r'(?m)^careless: \d+ s: the choice [1-9]\d*\.\d, the build \d+\.\d, their input '
                r'\d+\.\d, the examples \d+\.\d, ending the rest \d+\.\d, the end \d+\.\d$', said)),
                expected, said)
        self.assertNotIn('the build', self.report(['copy'], {})[1])

    def in_time(self, does, *names, at_a_time=2, seconds=None):
        """What in_time() gives of jobs of these names, when `does` stands for in_turn()."""
        parts = careless.Parts()
        with mock.patch.object(careless, 'in_turn', does), \
                mock.patch.dict(os.environ, {careless.MARK: 'none-%d' % os.getpid()}):
            got = []
            for job, text, _ in careless.in_time([(n,) for n in names], at_a_time, seconds, parts):
                (self.root / ('came-' + job[0])).touch()
                got.append((job[0], text))
            return got

    def test_results_come_as_they_are_ready(self):
        def does(job):
            for _ in range(200 if job[0] == 'slow' else 0):
                if (self.root / 'came-c').exists():
                    break
                time.sleep(0.05)
            return tempfile.gettempdir(), (0, [], set())
        got = self.in_time(does, 'slow', 'a', 'b', 'c')
        self.assertEqual([n for n, _ in got], ['a', 'b', 'c', 'slow'])
        self.assertEqual(len({t for _, t in got}), 1)
        self.assertFalse(os.path.exists(got[0][1]))  # their files were of the run
        self.assertNotEqual(got[0][1], tempfile.gettempdir())

    def test_no_more_run_at_a_time_than_were_asked_for(self):
        def does(job):
            mine = self.root / ('runs-' + job[0])
            mine.touch()
            time.sleep(0.2)
            many = len(list(self.root.glob('runs-*')))
            mine.unlink()
            return str(many), (0, [], set())
        self.assertLessEqual({int(t) for _, t in self.in_time(does, *'abcdef')}, {1, 2})

    def test_the_limit_ends_a_process_that_does_not_hear(self):
        def does(job):
            signal.signal(signal.SIGTERM, signal.SIG_IGN)
            time.sleep(14 if job[0] == 'deaf' else 0)
            return 'text', (0, [], set())
        began = time.monotonic()
        got = self.in_time(does, 'deaf', 'a', 'deaf', 'b', seconds=2)
        self.assertLess(time.monotonic() - began, 12)
        self.assertEqual(got, [('a', 'text'), ('deaf', ''), ('deaf', ''), ('b', '')])

    def test_an_error_of_the_tool_itself_is_not_lost(self):
        def does(job):
            raise KeyError(job[0] * 2)
        with self.assertRaisesRegex(RuntimeError, r"a: KeyError\('aa'\)"):
            self.in_time(does, 'a')

    def test_the_list_of_known_faults(self):
        self.assertTrue(all(why for of in careless.careless_report.load_known().values()
                            for why in of.values()))
        path = self.root / 'known.json'
        path.write_text('[{"example": "a", "trials": ["x", "y"], "why": "w"},'
                        ' {"example": "a", "trials": ["z"], "why": "v"}]')
        self.assertEqual(careless.careless_report.load_known(path),
                         {'a': {'x': 'w', 'y': 'w', 'z': 'v'}})
        for wrong in ('{"example": "a", "trials": ["x"], "why": ""}',
                      '{"example": "a", "trials": [], "why": "w"}', '{"example": "a"}'):
            path.write_text('[%s]' % wrong)
            with self.assertRaises(ValueError):
                careless.careless_report.load_known(path)


if __name__ == '__main__':
    unittest.main()
