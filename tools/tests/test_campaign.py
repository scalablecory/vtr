"""tools/fuzz/campaign.py on a fixture build tree: which targets it builds, what its merge
does to a committed corpus, and the smoke run. The fuzz targets are a script that answers as
libFuzzer does, a letter of an input being a feature; `cmake` is a recorder; nothing is
compiled. Mutations: tools/tests/campaign_mutations.json."""
import contextlib
import hashlib
import importlib.util
import io
import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest import mock

TOOLS = Path(__file__).resolve().parents[1]
_spec = importlib.util.spec_from_file_location('campaign', TOOLS / 'fuzz' / 'campaign.py')
campaign = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(campaign)

# A letter is a feature. A run finds "n" ("s" when it is short, as a smoke run is) and stops
# on a corpus with "!"; a merge copies to the first directory each input with a letter that
# directory lacks, and fails on "?".
RUNS = 123400  # with its two seeds: enough for the default hour
FUZZER = '''#!%s
import hashlib, json, pathlib, sys
flags = [a for a in sys.argv[1:] if a[0] == '-']
dirs = [pathlib.Path(a) for a in sys.argv[1:] if a[0] != '-']
value = dict(f[1:].split('=', 1) for f in flags)
texts = lambda d: [p.read_text() for p in sorted(d.iterdir())]
with open(sys.argv[0] + '.calls', 'a') as f:
    f.write(json.dumps([value, [[str(d), texts(d)] for d in dirs]]) + '\\n')
def add(text):
    (dirs[0] / hashlib.sha1(text.encode()).hexdigest()).write_text(text)
if 'merge' in value:
    have = set(''.join(texts(dirs[0])))
    for text in sorted((t for d in dirs[1:] for t in texts(d)), key=lambda t: (len(t), t)):
        if '?' in text:
            sys.exit('a merge that fails')
        if set(text) - have:
            have |= set(text)
            add(text)
    sys.exit(0)
loaded = set(''.join(t for d in dirs for t in texts(d)))
print('#2 INITED cov: %%d ft: %%d corp: 1/1b' %% (len(loaded), 2 * len(loaded)), file=sys.stderr)
if '!' in loaded:
    pathlib.Path(value['artifact_prefix'] + 'crash-1').write_text('!')
    sys.exit(77)
new = 's' if int(value['max_total_time']) == 10 else 'n'
add(new)
loaded.add(new)
print('#9 DONE cov: %%d ft: %%d corp: 1/1b' %% (len(loaded), 2 * len(loaded)), file=sys.stderr)
ran = [int(t[1:]) for d in dirs for t in texts(d) if t[:1] == '~']  # "~77" is a seed that says so
print('stat::number_of_executed_units: %%d' %% (ran or [%d])[0], file=sys.stderr)
''' % (sys.executable, RUNS)


def generated(text):
    """The name libFuzzer gives an input holding `text`."""
    return hashlib.sha1(text.encode()).hexdigest()


class Campaign(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.addCleanup(self.dir.cleanup)
        self.root = Path(self.dir.name)
        self.build = self.root / 'build/linux-fuzz'
        self.cmakes = []
        real = campaign.subprocess.run

        def run(cmd, **kwargs):
            if cmd[0] != 'cmake':
                return real(cmd, **kwargs)
            self.cmakes.append(cmd[1:])
            return mock.Mock(returncode=0)

        for name, value in (('ROOT', self.root), ('BUILD', self.build),
                            ('WORK', self.root / 'build/fuzz-campaigns')):
            p = mock.patch.object(campaign, name, value)
            p.start()
            self.addCleanup(p.stop)
        p = mock.patch.object(campaign.subprocess, 'run', run)
        p.start()
        self.addCleanup(p.stop)

    def target(self, name, seeds=None, corpus=None, built=True):
        """A target of the build tree with the committed corpus {file name: text}."""
        corpus = corpus or self.root / 'lib' / (name + '_corpus')
        corpus.mkdir(parents=True, exist_ok=True)
        for file, text in (seeds or {}).items():
            (corpus / file).write_text(text)
        at = self.build / 'vtr' / name
        at.mkdir(parents=True)
        (at / (name + '.corpus')).write_text('%s\n' % corpus)
        if built:
            (at / name).write_text(FUZZER)
            (at / name).chmod(0o755)
        return corpus

    def main(self, *argv):
        """(exit status or message, output lines) of `campaign.py ARGV`; `notes`: its other
        lines, on stderr."""
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err), \
                self.assertRaises(SystemExit) as stop:
            campaign.main(list(argv))
        self.notes = err.getvalue().splitlines()
        return stop.exception.code, out.getvalue().splitlines()

    def calls(self, name):
        """[(flags, [[directory, texts]])] of each run of a target."""
        log = self.build / 'vtr' / name / (name + '.calls')
        return [json.loads(line) for line in log.read_text().splitlines()] if log.exists() else []

    def corpus(self, directory):
        return {p.name: p.read_text() for p in directory.iterdir()}


class Building(Campaign):
    def test_only_the_named_targets_are_built_and_run(self):
        for name in ('a_fuzz', 'b_fuzz', 'c_fuzz'):
            self.target(name, {'hand': 'x'})
        status, _ = self.main('--jobs', '1', 'a_fuzz', 'c_fuzz')
        self.assertEqual(status, 0)
        self.assertEqual(self.cmakes, [
            ['--preset', 'linux-fuzz'],
            ['--build', '--preset', 'linux-fuzz', '--target', 'a_fuzz', 'c_fuzz']])
        self.assertEqual([bool(self.calls(n)) for n in ('a_fuzz', 'b_fuzz', 'c_fuzz')],
                         [True, False, True])

    def test_without_names_every_target_is_built_and_run(self):
        self.target('a_fuzz', {'hand': 'x'})
        self.target('b_fuzz', {'hand': 'x'})
        self.assertEqual(self.main()[0], 0)
        self.assertEqual(self.cmakes[1], ['--build', '--preset', 'linux-fuzz'])
        self.assertTrue(self.calls('a_fuzz') and self.calls('b_fuzz'))

    def test_an_unknown_name_stops_it_before_the_build(self):
        self.target('a_fuzz', {'hand': 'x'})
        status, _ = self.main('a_fuzz', 'typo_fuzz')
        self.assertIn('no fuzz target typo_fuzz in', status)
        self.assertEqual(self.cmakes, [['--preset', 'linux-fuzz']])
        self.assertEqual(self.calls('a_fuzz'), [])

    def test_no_build_names_what_is_not_built(self):
        self.target('a_fuzz', {'hand': 'x'})
        self.target('b_fuzz', {'hand': 'x'}, built=False)
        status, _ = self.main('--no-build', 'a_fuzz', 'b_fuzz')
        self.assertEqual(status, 'not built: b_fuzz (run without --no-build)')
        self.assertIn('no fuzz target c_fuzz', self.main('--no-build', 'c_fuzz')[0])
        self.assertEqual((self.cmakes, self.calls('a_fuzz')), ([], []))


class Merging(Campaign):
    def test_hand_written_seeds_stay_and_generated_ones_are_reduced(self):
        # "hand" and "twin" cover the same: a merge from nothing would keep one of them.
        seeds = self.target('a_fuzz', {'hand': 'ab', 'twin.bin': 'ab', 'f' * 39: 'a',
                                       generated('a'): 'a', generated('bc'): 'bc'})
        status, lines = self.main('--merge', '--seconds', '60', 'a_fuzz')
        self.assertEqual(status, 0)
        self.assertEqual(self.corpus(seeds), {
            'hand': 'ab', 'twin.bin': 'ab', 'f' * 39: 'a', generated('bc'): 'bc',
            generated('n'): 'n'})
        self.assertIn('| 123,400 | 4 / 8 | 5 | clean |', lines[-1])
        self.assertIn(
            '[note] a_fuzz: the merge added 1 and deleted 1 of the files that libFuzzer names (40 '
            'hexadecimal digits); the 3 with other names stay', self.notes)

    def test_a_failed_merge_changes_nothing_and_fails_the_target(self):
        seeds = self.target('a_fuzz', {'hand': 'a?', generated('b'): 'b'})
        status, lines = self.main('--merge', 'a_fuzz')
        self.assertEqual(status, 1)
        self.assertEqual(self.corpus(seeds), {'hand': 'a?', generated('b'): 'b'})
        self.assertRegex(lines[-1], r'\| - \| FAILED \(the merge, .*/a_fuzz/merge\.log\) \|$')
        log = self.root / 'build/fuzz-campaigns/a_fuzz/merge.log'
        self.assertIn('a merge that fails', log.read_text())

    def test_the_corpus_is_left_alone_unless_a_merge_is_asked_for(self):
        seeds = self.target('a_fuzz', {generated('a'): 'a', generated('ab'): 'ab'})
        for more in ((), ('--no-merge',)):  # its old name
            self.assertEqual(self.main(*more, 'a_fuzz')[0], 0)
            self.assertEqual(self.corpus(seeds), {generated('a'): 'a', generated('ab'): 'ab'})
            self.assertIn('[note] a_fuzz: 1 input(s) found stay in %s; --merge adds' % (
                self.root / 'build/fuzz-campaigns/a_fuzz/corpus'), '\n'.join(self.notes))
        self.main('--merge', 'a_fuzz')
        self.assertIn('n', self.corpus(seeds).values())
        self.assertNotIn('--merge', '\n'.join(self.notes))

    def test_a_corpus_another_target_shares_only_grows(self):
        # "ab" adds nothing for a_fuzz once "a" and "b" are there; b_fuzz may need it.
        texts = ('a', 'b', 'ab')
        seeds = self.target('a_fuzz', {generated(t): t for t in texts})
        self.target('b_fuzz', corpus=seeds, built=False)
        self.assertEqual(self.main('--merge', 'a_fuzz')[0], 0)
        self.assertEqual(self.corpus(seeds), {generated(t): t for t in texts + ('n',)})


class Smoke(Campaign):
    def test_it_runs_from_the_committed_corpus_alone_and_then_the_long_run(self):
        seeds = self.target('a_fuzz', {'hand': 'ab'})
        self.main('--seconds', '60', 'a_fuzz')  # leaves "n" in the working corpus
        status, lines = self.main('--merge', '--smoke', '--seconds', '60', 'a_fuzz')
        self.assertEqual(status, 0)
        first, smoke, long, merge = self.calls('a_fuzz')
        self.assertEqual(first[0]['max_total_time'], '60')
        self.assertEqual((smoke[0]['max_total_time'], [t for _, t in smoke[1]]),
                         ('10', [[], ['ab']]))
        self.assertEqual((long[0]['max_total_time'], [t for _, t in long[1]]),
                         ('60', [['n'], ['ab'], ['s']]))
        self.assertEqual(long[1][1][0], str(seeds))
        self.assertIn('merge', merge[0])
        # Coverage gained over the seeds, though the long run loaded "n" and "s" at once.
        self.assertEqual(lines[-1], 'a_fuzz: 123,400 runs in 60 s; coverage 4 / 8, +2 / +4 '
                                    'over the 1 committed seeds')
        # What only the smoke run found is merged too.
        self.assertEqual(set(self.corpus(seeds).values()), {'ab', 'n', 's'})

    def test_its_working_directory_starts_empty_each_time(self):
        self.target('a_fuzz', {'hand': 'ab'})
        for _ in range(2):
            self.main('--smoke', 'a_fuzz')
        self.assertEqual(self.calls('a_fuzz')[2][1][0][1], [])
        # What it found is kept beside the long run's.
        kept = self.corpus(self.root / 'build/fuzz-campaigns/a_fuzz/corpus')
        self.assertEqual(sorted(kept.values()), ['n', 's'])

    def test_a_target_that_fails_at_once_is_not_run_long_or_merged(self):
        seeds = self.target('a_fuzz', {'hand': '!', generated('a'): 'a'})
        status, lines = self.main('--merge', '--smoke', '--seconds', '60', 'a_fuzz')
        self.assertEqual(status, 1)
        self.assertEqual(len(self.calls('a_fuzz')), 1)
        self.assertEqual(len(self.corpus(seeds)), 2)
        row = next(line for line in lines if line.startswith('| `a_fuzz`'))
        self.assertRegex(row, r'\| 10 \| .*FAILED \(exit 77; crash-1; .*/a_fuzz/smoke\.log\)')
        self.assertRegex(lines[-1], r'^a_fuzz: 0 runs in 10 s; .*; FAILED$')

    def test_without_it_the_output_is_the_table_alone(self):
        self.target('a_fuzz', {'hand': 'ab'})
        _, lines = self.main('--merge', 'a_fuzz')
        self.assertEqual(len(self.calls('a_fuzz')), 2)  # the run and the merge
        self.assertEqual([line[0] for line in lines], ['#', '|', '|', '|'])


class Artifacts(Campaign):
    def test_an_old_reproducer_does_not_fail_a_clean_run(self):
        self.target('a_fuzz', {'hand': 'a'})
        work = self.root / 'build/fuzz-campaigns/a_fuzz'
        work.mkdir(parents=True)
        (work / 'crash-0').write_text('old')
        self.assertEqual(self.main('a_fuzz')[0], 0)
        self.assertEqual((work / 'previous/crash-0').read_text(), 'old')
        self.assertIn('[note] a_fuzz: 1 reproducer(s) of an earlier run are kept in %s: crash-0'
                      % (work / 'previous'), self.notes)
        # Another of that name does not take its place; the same one again adds nothing.
        for text in ('other', 'third', 'other', 'old'):
            (work / 'crash-0').write_text(text)
            self.main('a_fuzz')
        self.assertEqual(self.corpus(work / 'previous'), {
            'crash-0': 'old', 'crash-0.1': 'other', 'crash-0.2': 'third'})
        self.main('a_fuzz')
        self.assertNotIn('earlier run', '\n'.join(self.notes))

    def test_few_inputs_are_a_warning(self):
        self.target('a_fuzz', {'hand': 'a'})
        self.assertEqual(self.main('--seconds', '1235', 'a_fuzz')[0], 0)
        self.assertRegex('\n'.join(self.notes), r'\[WARNING\] a_fuzz: 123,400 inputs in 1235 s '
                         r'are few, so clean means little \(under 100 a second\)')
        self.main('--seconds', '1234', 'a_fuzz')
        self.assertNotIn('WARNING', '\n'.join(self.notes))

    def test_too_few_inputs_are_not_clean_and_nothing_is_merged(self):
        # (inputs run, two of them seeds; seconds; what the note asks for, None for clean)
        for n, (ran, seconds, asks) in enumerate((
                (112, 60, 'ran 112 inputs in 60 s, 110 of them beside its seeds: under 10 a '
                          'second. An input waits for something'),
                (1001, 60, 'ran 1,001 inputs in 60 s, 999 of them beside its seeds: under 1,000. '
                           'Run it for longer, 61 s at this speed'),
                (502, 50, 'Run it for longer, 100 s at this speed'), (1002, 60, None),
                (1999, 200, 'under 10 a second'), (2000, 200, None),
                (2, 60, '0 of them beside its seeds'), (0, 60, 'ran 0 inputs'))):
            name = 'a%d_fuzz' % n
            seeds = self.target(name, {'hand': '~%d' % ran, generated('a'): 'a'})
            status, lines = self.main('--merge', '--smoke', '--seconds', str(seconds), name)
            row = next(line for line in lines if line.startswith('| `'))
            said = '\n'.join(self.notes)
            with self.subTest(ran=ran, seconds=seconds):
                self.assertEqual(status, 1 if asks else 0)
                self.assertTrue(row.endswith('| - | too few inputs |' if asks else '| clean |'))
                self.assertEqual('[TOO FEW]' in said, bool(asks), said)
                self.assertIn(asks or '', said)
                self.assertFalse(asks and '[WARNING]' in said)
                self.assertEqual(lines[-1].endswith('; TOO FEW INPUTS'), bool(asks))
                merged = any('merge' in flags for flags, _ in self.calls(name))
                self.assertEqual(merged, not asks)
                self.assertEqual(len(self.corpus(seeds)) == 2, bool(asks))

    def test_a_run_that_ends_while_it_loads_its_seeds_tried_nothing(self):
        self.target('a_fuzz', {'hand': 'a'})
        fuzzer = self.build / 'vtr/a_fuzz/a_fuzz'
        fuzzer.write_text(FUZZER.replace('#2 INITED', '#2 pulse '))
        self.assertEqual(self.main('--seconds', '60', 'a_fuzz')[0], 1)
        self.assertIn('[TOO FEW] a_fuzz ran 123,400 inputs in 60 s, 0 of them',
                      '\n'.join(self.notes))

    def test_a_crash_fails_the_run_and_nothing_is_merged(self):
        seeds = self.target('a_fuzz', {'hand': '!', generated('a'): 'a'})
        self.target('b_fuzz', {'hand': 'a'})
        status, lines = self.main('--merge', '--jobs', '1')
        self.assertNotIn('a_fuzz: 0 inputs', '\n'.join(self.notes))  # it failed: no more to say
        self.assertEqual(status, 1)
        self.assertIn('FAILED (exit 77; crash-1;', lines[-2])
        self.assertIn('| clean |', lines[-1])
        self.assertEqual(len(self.corpus(seeds)), 2)


if __name__ == '__main__':
    unittest.main()
