"""tools/preset_reach.py, `check.py affected-tests -p all`, and what a gate asks about changed
headers (gate_checks.new_headers and model_tests, gate.presets_with_tests). The sources are a
repository of the test's own; what the CMake files say is given as the interpreter would."""
import contextlib
import io
import os
from pathlib import Path
import subprocess
import sys
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import check  # noqa: E402
import gate  # noqa: E402
import gate_checks  # noqa: E402
import preset_reach  # noqa: E402
import reach  # noqa: E402

MODEL = 'hal/gem/include/vtr/gem/testing/model.hpp'
TREE = {
    MODEL: '',
    'hal/gem/include/vtr/gem/testing/rig.hpp': '#include <vtr/gem/testing/model.hpp>\n',
    'hal/gem/include/vtr/gem/gem.hpp': '',
    'hal/gem/src/gem.cpp': '#include <vtr/gem/gem.hpp>\n',
    'hal/gem/tests/gem_test.cpp': '#include <vtr/gem/testing/rig.hpp>\n',
    'platforms/board/src/demo.cpp': '#include <vtr/gem/testing/model.hpp>\n',
    'platforms/board/src/plain.cpp': '#include <vtr/gem/gem.hpp>\n',
}


def preset(root, sources, links, tests):
    """What cmake_tests.interpret gives: `tests` {name: (command's words, labels)}."""
    libraries = {'vtr_gem_hal': ['hal/gem/src/gem.cpp']}
    return SimpleNamespace(
        root=root, tests=list(tests), links=links,
        sources={t: [os.path.join(root, f) for f in fs] for t, fs in sources.items()},
        library_sources={t: [os.path.join(root, f) for f in fs] for t, fs in libraries.items()},
        commands={t: words[0] for t, (words, _) in tests.items()},
        words={t: words for t, (words, _) in tests.items()}, wrapped={},
        labels={t: labels for t, (_, labels) in tests.items()})


class Tree(unittest.TestCase):
    def setUp(self):
        there = tempfile.TemporaryDirectory()
        self.addCleanup(there.cleanup)
        self.root = os.path.realpath(there.name)
        for path, text in TREE.items():
            self.write(path, text)
        self.git('init', '-q')
        self.git('add', '-A')
        self.git('-c', 'user.name=x', '-c', 'user.email=x@x', 'commit', '-q', '-m', 'one')
        self.presets = {
            'linux': preset(self.root, {'gem_test': ['hal/gem/tests/gem_test.cpp']},
                            {'gem_test': ['vtr::gem-hal']}, {
                                'gem_test': (['gem_test'], []),
                                'gem_script': (['python3', 'x.py'], ['build-nothing'])}),
            'image': preset(self.root, {'demo': ['platforms/board/src/demo.cpp'],
                                        'plain': ['platforms/board/src/plain.cpp']},
                            {'demo': ['vtr_gem_hal'], 'plain': ['vtr::gem-hal']}, {
                                'demo_qemu': (['python3', 'q.py'], ['qemu', 'build-target:demo']),
                                'plain_qemu': (['python3', 'q.py'], ['build-target:plain'])}),
            'bare': preset(self.root, {}, {}, {})}
        for one in (patch.object(preset_reach.cmake_tests, 'interpret',
                                 side_effect=lambda p, _: self.presets[p]),
                    patch.object(check, 'ROOT', self.root),
                    patch.object(gate_checks, 'ROOT', self.root),
                    patch.object(check, 'preset_names', return_value=list(self.presets))):
            one.start()
            self.addCleanup(one.stop)

    def write(self, path, text):
        at = Path(self.root, path)
        at.parent.mkdir(parents=True, exist_ok=True)
        at.write_text(text)

    def git(self, *args):
        subprocess.run(['git', *args], cwd=self.root, check=True, capture_output=True)


class PresetReach(Tree):
    def of(self, header):
        return preset_reach.of([header], list(self.presets), self.root, set(TREE))[0]

    def test_a_test_counts_by_its_program_s_sources_through_other_headers(self):
        self.assertEqual(self.of(MODEL), {'linux': ['gem_test'], 'image': ['demo_qemu'],
                                          'bare': []})

    def test_and_by_the_sources_of_the_libraries_that_it_links(self):
        self.assertEqual(self.of('hal/gem/include/vtr/gem/gem.hpp'), {
            'linux': ['gem_test'], 'image': ['demo_qemu', 'plain_qemu'], 'bare': []})

    def test_a_source_that_a_test_s_command_names_counts(self):
        self.presets['bare'] = preset(self.root, {}, {}, {'refused': (
            ['g++', self.root + '/platforms/board/src/demo.cpp'], ['build-nothing'])})
        self.assertEqual(self.of(MODEL)['bare'], ['refused'])

    def affected(self, *headers, names=False):
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            status = reach.cmd_affected_tests(SimpleNamespace(
                header=','.join(headers), preset='all', names=names), check)
        return status, out.getvalue(), err.getvalue()

    def test_affected_tests_names_each_preset_with_what_only_it_has(self):
        self.presets['bare'] = self.presets['linux']
        self.assertEqual(self.affected('model.hpp'), (0, (
            'affected-tests: 3 of 3 presets have a test built from %s:\n'
            '  linux: 1: gem_test\n  image: 1: demo_qemu\n'
            '  bare: 1, 0 of them on no preset above\n') % MODEL, ''))

    def test_a_long_list_is_cut_unless_the_names_are_asked_for(self):
        tests = {'t%d' % i: (['gem_test'], []) for i in range(14)}
        self.presets['linux'] = preset(self.root, {'gem_test': ['hal/gem/tests/gem_test.cpp']},
                                       {}, tests)
        self.assertIn('t11 and 2 more (--names)\n', self.affected(MODEL)[1])
        self.assertIn('t11,t12,t13\n', self.affected(MODEL, names=True)[1])

    def test_a_preset_that_cannot_be_read_is_named_and_fails_the_call(self):
        def interpret(name, _):
            if name == 'image':
                raise preset_reach.cmake_tests.Unsupported('x() is not known')
            return self.presets[name]
        with patch.object(preset_reach.cmake_tests, 'interpret', side_effect=interpret):
            status, out, err = self.affected(MODEL)
        self.assertEqual(status, check.DID_NOT_RUN)
        self.assertIn('  linux: 1: gem_test\n', out)
        self.assertIn('[INCOMPLETE] which tests image has is not known: x() is not known', err)

    def test_an_unknown_header_is_refused(self):
        self.assertEqual(self.affected('nosuch.hpp')[:2], (check.DID_NOT_RUN, ''))


class GateChecks(Tree):
    DIRS = {'gem': 'hal/gem', 'board': 'platforms/board'}

    def test_only_a_public_header_that_main_does_not_have_is_new(self):
        new = 'hal/gem/include/vtr/gem/new.hpp'
        self.write(new, '')
        changed = {new, MODEL, 'hal/gem/include/vtr/gem/gone.hpp', 'hal/gem/tests/new.hpp',
                   'hal/gem/include/vtr/gem/new.txt', 'hal/gemini/include/vtr/x.hpp'}
        self.write('hal/gem/tests/new.hpp', '')
        self.write('hal/gemini/include/vtr/x.hpp', '')
        self.write('hal/gem/include/vtr/gem/new.txt', '')
        with patch.object(gate_checks.merge_base, 'with_main', return_value=('HEAD', 'main')):
            self.assertEqual(gate_checks.new_headers(['gem'], self.DIRS, changed), [new])
            self.assertEqual(gate_checks.new_headers(['gem'], self.DIRS, {MODEL}), [])
            self.assertEqual(gate_checks.new_headers(['gem'], self.DIRS, None), [])

    def test_the_tests_of_a_changed_model_that_only_other_presets_have(self):
        def tests(changed, presets):
            return gate_checks.model_tests(['gem'], self.DIRS, changed, presets)
        self.assertEqual(tests({MODEL}, {'linux'}), [('image', ['demo_qemu'])])
        self.assertEqual(tests({MODEL}, {'linux', 'image'}), [])
        self.assertEqual(tests({'hal/gem/include/vtr/gem/gem.hpp'}, {'linux'}), [])
        self.assertEqual(tests({'hal/gem/include/vtr/gem/testing/gone.hpp'}, {'linux'}), [])
        self.assertEqual(tests(None, {'linux'}), [])
        self.presets['bare'] = self.presets['image']  # each test once
        self.assertEqual(tests({MODEL}, {'linux'}), [('image', ['demo_qemu'])])

    def test_a_test_that_a_hosted_preset_has_is_left_to_it(self):
        self.presets['linux-gcc'] = self.presets.pop('linux')
        with patch.object(check, 'preset_names', return_value=list(self.presets)):
            self.assertEqual(gate_checks.model_tests(['gem'], self.DIRS, {MODEL}, set()),
                             [('image', ['demo_qemu'])])

    def test_no_test_of_windows_where_it_is_not_installed(self):
        self.presets[gate_checks.WINDOWS] = self.presets.pop('image')
        with patch.object(check, 'preset_names', return_value=list(self.presets)), \
                patch.object(gate_checks, 'absent_here', return_value=True) as absent:
            self.assertEqual(gate_checks.model_tests(['gem'], self.DIRS, {MODEL}, {'linux'}), [])
            absent.return_value = False
            self.assertEqual(len(gate_checks.model_tests(['gem'], self.DIRS, {MODEL},
                                                         {'linux'})), 1)


class GivenPresets(unittest.TestCase):
    """gate.presets_with_tests: which of the presets given by hand a component has a test on."""

    def given(self, names, presets, known=None):
        there = {'p': {'a_test': 'libraries/x/a', 'b_test': 'libraries/x/b'},
                 'q': {'a_test': 'libraries/x/a'}, 'r': {}}
        dirs = {n: 'libraries/x/' + n for n in 'abc'}
        with patch.object(gate, 'registered', side_effect=known or there.get), \
                patch.object(gate.own_tests, 'components', return_value=dirs), \
                patch.object(check, 'component_dir', side_effect=dirs.get):
            return gate.presets_with_tests(names, dirs, presets)

    def test_each_component_has_those_with_a_test_of_it(self):
        self.assertEqual(self.given(['a', 'b', 'c'], 'p,q,r'), {'a': 'p,q', 'b': 'p', 'c': ''})

    def test_nothing_is_left_out_when_none_has_a_test_or_no_preset_was_given(self):
        self.assertEqual(self.given(['b', 'c'], 'q,r'), {})
        self.assertEqual(self.given(['a'], None), {})

    def test_nothing_is_left_out_when_the_cmake_files_cannot_be_read(self):
        def unreadable(_):
            raise gate.cmake_tests.Unsupported('x')
        self.assertEqual(self.given(['a', 'c'], 'p', unreadable), {})


if __name__ == '__main__':
    unittest.main()
