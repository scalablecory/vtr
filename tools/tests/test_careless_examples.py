"""tools/usage/careless_examples.py: which examples are tried, and what is made ready for them.
Mutations: tools/tests/careless_mutations.json."""
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

TOOLS = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(TOOLS / 'usage'))
import careless_examples as examples  # noqa: E402

MEDIA = 'libraries/media/'


class CarelessExamples(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name).resolve()
        patched = mock.patch.object(examples, 'ROOT', self.root)
        patched.start()
        self.addCleanup(patched.stop)

    def put(self, path, text='x\n'):
        path = self.root / path
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text)

    def git(self, *args):
        subprocess.run(['git', '-C', self.root, '-c', 'user.name=t', '-c', 'user.email=t@t',
                        *args], check=True, capture_output=True)

    def known(self):
        """Two examples of wav, one of them with a driver, and one of flac; made as ctest and
        CMake describe them."""
        def test(name, *more, labels=(), **properties):
            return {'name': name, 'command': ['run', *more, '%s/build/p/%s' % (self.root, name)],
                    'properties': [{'name': 'LABELS', 'value': ['example', *labels]},
                                   *({'name': n, 'value': v} for n, v in properties.items())]}
        described = {'tests': [
            test('meter_runs', labels=['build-target:meter'], FIXTURES_REQUIRED=['take'],
                 WORKING_DIRECTORY='/there'),
            test('odd_runs', '%s/%swav/examples/odd.py' % (self.root, MEDIA)),
            test('record_runs', labels=['build-target:record', 'build-target:hum'],
                 FIXTURES_SETUP=['take'], FIXTURES_REQUIRED=['tone']),
            test('tone', labels=['build-target:tone_maker'], FIXTURES_SETUP=['tone']),
            test('flac_runs'), {'name': 'not_built_runs'}, test('wav_test')]}
        source = '%s/%s' % (self.root, MEDIA)
        sources = {'meter': [source + 'wav/examples/meter.cpp'],
                   'odd': [source + 'wav/examples/meter.cpp', '/usr/include/x.h'],
                   'record': [source + 'wav/examples/record.cpp'],
                   'flac': [source + 'flac/examples/flac.cpp',
                            str(self.root / 'build/made.cpp')]}
        dirs = {n + '_runs': MEDIA + 'wav' for n in ('meter', 'odd', 'record')}
        return examples.from_ctest(described, sources, {**dirs, 'flac_runs': MEDIA + 'flac'})

    def test_an_example_is_described_whole(self):
        known, targets = self.known()
        self.assertEqual(sorted(known), ['flac', 'meter', 'odd', 'record'])
        meter = known['meter']
        self.assertEqual((meter.where, meter.targets, meter.directory),
                         ('/there', ('meter',), MEDIA + 'wav'))
        self.assertEqual(known['odd'].sources, {MEDIA + 'wav/examples/meter.cpp'})
        self.assertEqual(known['flac'].sources, {MEDIA + 'flac/examples/flac.cpp'})
        self.assertEqual(targets['record_runs'], ('record', 'hum'))

    def test_what_makes_the_input_comes_first(self):
        known, _ = self.known()
        self.assertEqual(known['meter'].needs, ('tone', 'record_runs'))
        self.assertEqual(known['odd'].needs, ())

    def test_the_examples_of_a_component(self):
        known, _ = self.known()
        self.assertEqual(examples.of_components(known, ['wav']), {'meter', 'odd', 'record'})
        self.assertEqual(examples.of_components(known, ['wav', 'flac']), set(known))
        self.assertEqual(examples.of_components(known, ['av']), set())

    def test_only_those_that_a_change_reaches(self):
        known, _ = self.known()
        wav = MEDIA + 'wav/'
        for changed, expected in (
                ([wav + 'examples/meter.cpp'], {'meter', 'odd'}),
                ([wav + 'examples/odd.py'], {'odd'}),
                ([wav + 'examples/record.cpp'], {'record'}),
                ([wav + 'examples/helper.hpp'], {'meter', 'odd', 'record'}),
                ([wav + 'include/vtr/wav/file.hpp', wav + 'README.md'], set()),
                ([MEDIA + 'flac/examples/flac.cpp'], set()),
                ([], set())):
            self.assertEqual(examples.of_components(known, ['wav'], frozenset(changed)), expected,
                             changed)

    def test_what_differs_from_a_revision(self):
        for name in ('changed', 'committed', 'same', 'moved'):
            self.put(name)
        self.git('init', '-q')
        self.git('add', '.')
        self.git('commit', '-qm', 'one')
        self.put('committed', 'y\n')
        self.git('mv', 'moved', 'there')
        self.git('commit', '-qam', 'two')
        self.put('changed', 'y\n')
        self.put('new')
        self.assertEqual(examples.changed_since('HEAD~1'),
                         {'changed', 'committed', 'moved', 'there', 'new'})
        self.assertEqual(examples.changed_since('HEAD'), {'changed', 'new'})
        with self.assertRaisesRegex(examples.Unready, 'no revision nowhere'):
            examples.changed_since('nowhere')

    def test_the_sources_of_the_examples(self):
        for path in ('hal/linux/uring/examples/a.cpp', MEDIA + 'wav/examples/b.cpp',
                     MEDIA + 'wav/examples/c.hpp', MEDIA + 'wav/src/d.cpp', 'examples/app/e.cpp'):
            self.put(path)
        self.git('init', '-q')
        self.git('add', '.')
        self.assertEqual(examples.sources(), {'hal/linux/uring/examples/a.cpp',
                                              MEDIA + 'wav/examples/b.cpp'})

    def test_the_programs_are_built_or_nothing_is_run(self):
        self.put('tools/check.py', 'import sys\nprint("asked", *sys.argv[1:])\n'
                                   'open("%s/asked", "a").write(" ".join(sys.argv[1:]))\n'
                                   'sys.exit("bad" in sys.argv[-1])\n' % self.root)
        examples.build('p', set())
        self.assertFalse((self.root / 'asked').exists())
        examples.build('p', {'two', 'one'})
        self.assertEqual((self.root / 'asked').read_text(), 'build -p p one,two')
        with self.assertRaisesRegex(examples.Unready, 'do not build:\nasked build -p p bad'):
            examples.build('p', {'bad'})

    def test_the_input_is_made(self):
        self.put('build/p/CTestTestfile.cmake',
                 'add_test(make.it "touch" "%s/made")\nadd_test(makexit "touch" "%s/other")\n'
                 'add_test(fails "false")\n' % (self.root, self.root))
        self.assertEqual(examples.make_inputs('p', ['make.it', 'fails']), ['fails'])
        self.assertTrue((self.root / 'made').exists())
        self.assertFalse((self.root / 'other').exists())

    def test_a_preset_that_is_not_configured(self):
        with self.assertRaisesRegex(examples.Unready, 'build/p is not configured'):
            examples.of_preset('p')


if __name__ == '__main__':
    unittest.main()
