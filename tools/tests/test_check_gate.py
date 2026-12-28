"""tools/check.py gate: `--only STEP[,STEP]` runs only the named steps, the standalone step
is skipped when nothing of the component, nor what its configure reads, changed since main's
merge base (`--standalone` forces it), `--changed` finds the components and leaves out what
they do not reach, `--slowest N` names the slowest tests, and `precheck` runs the checks that
need no test. The steps themselves are replaced by fakes: nothing builds. What a change
reaches is test_gate_reach.py's."""
import argparse
import contextlib
import io
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import time
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'check-release'))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import check  # noqa: E402
import early_checks  # noqa: E402
import gate  # noqa: E402
import gate_checks  # noqa: E402
import gate_fakes  # noqa: E402
import listing  # noqa: E402
import probe_checks  # noqa: E402  what the release check reads as evidence

gate.deps_passed.passed = lambda root: None  # not what ran in this checkout

TREE = {
    'libraries/core/a/CMakeLists.txt':
        'vtr_library(NAME a KIND portable SOURCES src/a.cpp DEPS b vtr::core)\n'
        'vtr_test(NAME a_test SOURCES tests/a_test.cpp DEPS a e TIMEOUT 60)\n',
    'libraries/core/a/src/a.cpp': 'int a;\n',
    'libraries/core/a/tests/extra.cmake': '# test helpers\n',
    'libraries/core/b/CMakeLists.txt': 'vtr_require(c)\nvtr_library(NAME b KIND portable)\n',
    'libraries/core/c/CMakeLists.txt': 'vtr_library(NAME c KIND portable HEADER_ONLY)\n',
    'libraries/core/core/CMakeLists.txt': 'vtr_library(NAME core KIND portable)\n',
    'libraries/core/d/CMakeLists.txt': 'vtr_library(NAME d KIND portable)\n',
    'libraries/core/e/CMakeLists.txt': 'vtr_library(NAME e KIND portable)\n',
    'cmake/vtr.cmake': '# helpers\n',
}


class Fixture(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.root = self.dir.name
        for path, text in TREE.items():
            self.write(path, text)

    def tearDown(self):
        self.dir.cleanup()

    def write(self, path, text):
        p = Path(self.root, path)
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(text)

    def git(self, *args):
        subprocess.run(['git', '-c', 'user.name=t', '-c', 'user.email=t@t', *args],
                       cwd=self.root, capture_output=True, text=True, check=True)


class Steps(unittest.TestCase):
    def test_every_step_by_default_and_the_named_ones_with_only(self):
        self.assertEqual(gate.gate_steps(None), set(gate.GATE_STEPS))
        self.assertEqual(gate.gate_steps('tests,standalone'), {'tests', 'standalone'})
        self.assertEqual(gate.gate_steps('early,lint'),
                         {'precheck', 'standalone', 'careless', 'lint'})

    def test_an_unknown_step_is_refused(self):
        with self.assertRaisesRegex(ValueError, 'unknown gate step build'):
            gate.gate_steps('tests,build')
        with self.assertRaises(ValueError):
            gate.gate_steps(',')


class StandaloneInputs(Fixture):
    def test_deps_lists_and_requires_are_read(self):
        self.assertEqual(gate.cmake_dep_names('libraries/core/a', self.root),
                         {'b', 'core', 'a', 'e'})
        self.assertEqual(gate.cmake_dep_names('libraries/core/b', self.root), {'c'})

    def test_a_link_to_the_tree_it_lies_in_is_not_followed_nor_a_build_folder_read(self):
        a = Path(self.root, 'libraries/core/a')
        a.joinpath('up').symlink_to(self.root, target_is_directory=True)
        self.write('libraries/core/a/examples/CMakeLists.txt', 'vtr_require(d)\n')
        for name in ('build', '.git'):
            self.write('libraries/core/a/%s/x/CMakeLists.txt' % name, 'vtr_require(stale)\n')
        found = sorted(gate.cmake_lists(a))
        self.assertEqual(found, [str(a / 'CMakeLists.txt'), str(a / 'examples/CMakeLists.txt')])
        self.assertEqual(gate.cmake_dep_names('libraries/core/a', self.root),
                         {'b', 'core', 'a', 'e', 'd'})

    def test_required_components_count_transitively(self):
        self.assertEqual(gate.standalone_inputs('libraries/core/a', self.root),
                         {'libraries/core/' + n for n in ('a', 'b', 'c', 'core', 'e')})


class Skip(Fixture):
    """standalone_skip and changed_since_main in a git repository, a branch off main."""

    A = 'libraries/core/a'

    def setUp(self):
        super().setUp()
        self.git('init', '-q', '-b', 'main')
        self.git('add', '-A')
        self.git('commit', '-q', '-m', 'base')
        self.git('checkout', '-q', '-b', 'work')

    def skip(self, force=False):
        self.said = io.StringIO()
        with contextlib.redirect_stdout(self.said):
            return gate.standalone_skip('a', self.A, force, self.root)

    def test_skipped_when_nothing_of_it_changed(self):
        self.write('libraries/core/d/CMakeLists.txt', '# a component it does not require\n')
        self.write(self.A + '/README.md', 'words\n')
        self.git('add', '-A')
        self.git('commit', '-q', '-m', 'elsewhere')
        self.assertIn("changed since main's merge base (--standalone runs it)", self.skip())
        self.assertNotIn(';', self.skip())
        self.assertIsNone(self.skip(force=True))

    def test_runs_when_its_source_changed_committed_or_not(self):
        self.write(self.A + '/src/a.cpp', 'int a = 1;\n')
        self.assertIsNone(self.skip())
        self.assertIn('standalone a runs: %s/src/a.cpp changed' % self.A, self.said.getvalue())
        self.git('commit', '-q', '-am', 'source')
        self.assertIsNone(self.skip())

    def test_runs_when_a_file_of_it_is_untracked(self):
        self.write(self.A + '/tests/new test.cpp', '\n')
        self.assertIsNone(self.skip())
        self.assertIn('/tests/new test.cpp changed', self.said.getvalue())

    def test_runs_when_a_file_was_deleted_or_moved_away(self):
        self.git('mv', self.A + '/src/a.cpp', 'libraries/core/d/moved.cpp')
        self.git('commit', '-q', '-m', 'moved')
        self.assertIsNone(self.skip())
        self.assertIn('%s/src/a.cpp changed' % self.A, self.said.getvalue())
        self.git('reset', '-q', '--hard', 'main')
        self.git('rm', '-q', self.A + '/src/a.cpp')
        self.assertIsNone(self.skip())

    def test_runs_when_there_is_no_main(self):
        self.git('branch', '-q', '-m', 'main', 'trunk')
        self.assertIsNone(self.skip())
        self.assertIn('git cannot tell', self.said.getvalue())

    def test_a_changed_library_it_requires_is_named_beside_the_skip(self):
        self.write('libraries/core/c/src/c.cpp', 'int c;\n')
        why = self.skip()
        self.assertIn('; c changed: its tests did not run unoptimized', why)
        self.assertIn('check.py test -p linux-coverage --component-set a', why)


class Gate(gate_fakes.Alone):
    """cmd_gate and gate_component with every step a fake."""

    def run_gate(self, where='libraries/net/tcp', **kw):
        args = argparse.Namespace(component='tcp', presets=None, base=None, no_fix=True,
                                  only=None, standalone=False)
        vars(args).update(kw)
        out = io.StringIO()
        with patch.object(check, 'component_dir', return_value=where), \
                patch.object(check, 'cmd_lint', return_value=0) as lint, \
                patch.object(gate, 'gate_script', return_value=True) as script, \
                patch.object(gate, 'gate_component', return_value=True) as comp, \
                patch.object(check, 'hosted_components', return_value=[]), \
                patch.object(check, 'build', return_value=True) as build, \
                patch.object(gate, 'testing_presets', side_effect=lambda cdir, usual: usual), \
                contextlib.redirect_stdout(out):
            result = gate.cmd_gate(args)
        return result, out.getvalue(), lint, script, comp, build

    def test_only_runs_the_named_steps(self):
        result, out, lint, script, comp, build = self.run_gate(only='tests,release')
        self.assertEqual(result, 0, out)
        lint.assert_not_called()
        script.assert_not_called()  # deps
        build.assert_not_called()  # the link probe
        self.assertEqual(comp.call_args.args[3], {'tests', 'release'})
        self.assertIn('gate tcp: the steps tests, release passed (only these ran', out)
        self.assertNotIn('all steps passed', out)

    def test_naming_standalone_forces_it(self):
        comp = self.run_gate(only='standalone')[4]
        self.assertTrue(comp.call_args.args[4])
        comp = self.run_gate()[4]
        self.assertFalse(comp.call_args.args[4])
        comp = self.run_gate(standalone=True)[4]
        self.assertTrue(comp.call_args.args[4])

    def test_early_is_precheck_s_checks_and_the_standalone_step_of_what_changed(self):
        result, out, lint, script, comp, build = self.run_gate(only='early')
        self.assertEqual(result, 0, out)
        self.assertEqual(self.prechecks.call_args.args[0], ['tcp'])
        self.assertTrue(self.prechecks.call_args.args[4])  # the 32-bit link probes too
        for one in (lint, script, build):
            one.assert_not_called()
        self.assertIn('standalone', comp.call_args.args[3])
        self.assertNotIn('tests', comp.call_args.args[3])
        self.assertFalse(comp.call_args.args[4])  # not whatever changed
        self.assertIn('gate tcp: the steps precheck, standalone, careless passed (only these ran',
                      out)
        self.assertTrue(self.run_gate(only='early', standalone=True)[4].call_args.args[4])

    def test_early_runs_both_whatever_fails_and_what_precheck_did_is_not_done_again(self):
        self.prechecks.return_value = ['docs']
        result, out, lint, script, comp, build = self.run_gate(only='early,release,probe')
        self.assertEqual(result, 1)
        comp.assert_called_once()
        self.assertNotIn('release', comp.call_args.args[3])
        self.assertEqual([c.args[0] for c in build.call_args_list],
                         ['kvm-x86_64', 'qemu-aarch64', 'qemu-aarch64-kernel'])
        self.assertIn('gate tcp: precheck failed (shared by all)', out)
        self.assertNotIn('passed', out)

    def test_a_file_that_early_formatted_is_named(self):
        with patch.object(gate, 'file_ids', side_effect=[{'a.cpp': 1}, {'a.cpp': 2}]):
            out = self.run_gate(only='early', no_fix=False)[1]
        self.assertIn('; its formatter rewrote a.cpp: read and commit them', out)

    def test_a_whole_gate_runs_every_step(self):
        result, out, lint, script, comp, build = self.run_gate()
        self.assertEqual(result, 0, out)
        self.assertEqual(self.prechecks.call_args.args[0], ['tcp'])
        self.assertTrue(lint.call_args.args[0].tidy_only)
        lint.assert_called_once()
        script.assert_called_once()
        # The link probe: precheck built the two 32-bit ones.
        self.assertEqual([c.args[0] for c in build.call_args_list],
                         ['kvm-x86_64', 'qemu-aarch64', 'qemu-aarch64-kernel'])
        self.assertIn('gate tcp: all steps passed', out)

    def test_a_step_that_a_component_does_not_have_is_said(self):
        for where, kinds in (('examples/tcp', ('release', 'standalone')),
                             ('platforms/tcp', ('standalone',)), ('hal/tcp', ())):
            result, out, *_ = self.run_gate(where=where)
            self.assertEqual(result, 0, out)
            for kind in ('release', 'standalone'):
                self.assertEqual('[skip] %s tcp: a component in %s/ has no such step' % (
                    kind, where.split('/')[0]) in out, kind in kinds, (where, kind))

    def test_a_gate_whose_steps_none_applies_fails(self):
        for only in ('release', 'standalone', 'probe', 'release,probe'):
            result, out, _, _, comp, _ = self.run_gate(only=only, where='examples/tcp')
            self.assertEqual(result, check.DID_NOT_RUN, out)
            self.assertIn('[FAIL] gate tcp: no step that --only names applies to it', out)
            self.assertNotIn('passed', out)
            comp.assert_not_called()

    def test_unmerged_files_are_named_and_nothing_runs(self):
        self.unmerged.return_value = ['PLAN.md', 'tools/gate.py']
        for how in ({}, {'only': 'tests'}, {'changed': True, 'component': None}):
            result, out, lint, script, comp, build = self.run_gate(**how)
            self.assertEqual((result, out), (
                check.DID_NOT_RUN, '[FAIL] gate: nothing ran, as git has 2 unmerged file(s): '
                                   'PLAN.md, tools/gate.py\n'))
            for one in (lint, script, comp, build, self.prechecks):
                one.assert_not_called()

    def test_an_unknown_step_fails_before_any_step(self):
        result, out, lint, script, comp, build = self.run_gate(only='tset')
        self.assertEqual(result, 1)
        self.assertIn('unknown gate step tset', out)
        lint.assert_not_called()
        comp.assert_not_called()


class Presets(unittest.TestCase):
    """The presets a gate tests a component on when none is named."""

    TESTS = {'linux-gcc': {'x': 'platforms/twin/tests', 'y': 'libraries/a/b'},
             'kvm-x86_64': {'x': 'platforms/pc', 'y': 'examples/demo'},
             'qemu-aarch64': {'y': 'examples/demo', 'z': 'platforms/twin2'},
             'qemu-aarch64-kernel': {'z': 'platforms/twin/tests'},
             'windows-clang': {'w': 'hal/windows/w'},
             'linux-clang': {'y': 'libraries/a/b', 'u': 'hal/wasm', 's': 'examples/site'},
             'wasm': {'p': 'hal/wasm', 'q': 'examples/page', 'r': 'examples/site',
                      'y': 'libraries/a/b'}}

    def presets(self, cdir, asked=None, tests=None):
        for cached in (gate.testing_presets, gate.registered):
            cached.cache_clear()
            self.addCleanup(cached.cache_clear)
        out = io.StringIO()
        with patch.object(gate.cmake_tests, 'test_dirs', side_effect=tests or (
                lambda p, root: self.TESTS.get(p, {}))), contextlib.redirect_stdout(out):
            for _ in range(2):  # a gate asks twice
                steps = gate.component_steps(cdir.split('/')[-1], cdir, asked, {'tests'})
        self.said = out.getvalue()
        return ','.join(p for _, p in steps)

    def test_the_usual_ones_when_one_of_them_has_a_test(self):
        self.assertEqual(self.presets('libraries/a/b'), 'linux-gcc,linux-clang,linux-asan')
        self.assertEqual(self.presets('platforms/pc'), 'kvm-x86_64')
        self.assertEqual(self.said, '')

    def test_what_runs_in_a_browser_is_tested_in_one(self):
        # A page's tests are on another preset than those of its scripts: a gate runs both.
        self.assertEqual(self.presets('hal/wasm'), 'linux-gcc,linux-clang,linux-asan,wasm')
        self.assertEqual(self.presets('examples/site'), 'linux-gcc,linux-clang,linux-asan,wasm')
        self.assertEqual(self.presets('examples/page'), 'wasm')

    def test_else_those_that_have_one_and_a_line_says_so(self):
        # With the script of the image, which runs on the host.
        self.assertEqual(self.presets('platforms/twin'), 'qemu-aarch64-kernel,linux-gcc')
        self.assertEqual(self.said, 'gate: platforms/twin has no test on kvm-x86_64: its '
                                    'presets are qemu-aarch64-kernel\n')
        self.assertEqual(self.presets('examples/demo'), 'kvm-x86_64,qemu-aarch64')
        self.assertEqual(self.presets('hal/windows/w'), 'windows-clang')

    def test_named_presets_are_taken_as_they_are(self):
        self.assertEqual(self.presets('platforms/twin', 'kvm-x86_64'), 'kvm-x86_64')

    def test_the_usual_ones_when_nothing_says_otherwise(self):
        self.assertEqual(self.presets('platforms/none'), 'kvm-x86_64')
        self.assertEqual(self.presets('platforms/twin', tests=ValueError('x')), 'kvm-x86_64')


class DepsPassed(gate_fakes.Alone):
    """The deps step takes a pass of `ci.sh deps` at this very tree."""

    def run_gate(self, when, only):
        args = argparse.Namespace(component='tcp', presets=None, base=None, no_fix=True,
                                  only=only, standalone=False)
        out = io.StringIO()
        with patch.object(check, 'component_dir', return_value='libraries/net/tcp'), \
                patch.object(gate.deps_passed, 'passed', return_value=when), \
                patch.object(check, 'cmd_lint', return_value=0), \
                patch.object(gate, 'gate_component', return_value=True), \
                patch.object(check, 'hosted_components', return_value=['tcp']), \
                patch.object(gate, 'gate_script', return_value=True) as script, \
                contextlib.redirect_stdout(out):
            self.assertEqual(gate.cmd_gate(args), 0, out.getvalue())
        return [c.args[0] for c in script.call_args_list], out.getvalue()

    def test_it_is_not_run_again_and_a_line_says_when_it_passed(self):
        ran, out = self.run_gate('12:34', None)
        self.assertEqual(ran, [])
        self.assertIn('[skip] deps: `tools/ci.sh deps` passed at 12:34 on these same files', out)
        self.assertIn('all steps passed', out)

    def test_it_runs_without_one_and_when_it_is_asked_for(self):
        self.assertEqual(self.run_gate(None, None)[0], ['deps'])
        self.assertEqual(self.run_gate('12:34', 'deps')[0], ['deps'])

    def test_it_says_why_a_pass_on_record_does_not_count(self):
        with patch.object(gate.gate_record, 'deps_again', return_value='x was built'):
            self.assertIn('[note] deps runs again: x was built\n', self.run_gate(None, None)[1])
            self.assertNotIn('runs again:', self.run_gate(None, 'deps')[1])


class DepsAgain(unittest.TestCase):
    def test_what_ended_a_pass(self):
        deps, record = gate.deps_passed, gate.gate_record
        with tempfile.TemporaryDirectory() as root, patch.object(deps, 'tree', lambda _: self.tree):
            self.tree = 'one'
            for name in ('linux-gcc', 'linux-asan'):
                Path(root, 'build', name).mkdir(parents=True)
                Path(root, 'build', name, 'build.ninja').write_text('x')
            self.assertIsNone(record.deps_again(root))  # there was none
            self.assertTrue(deps.record(root, 'one'))
            self.assertIsNone(record.deps_again(root))
            self.tree = 'two'
            self.assertRegex(record.deps_again(root), r'^a file, main or origin/main changed '
                                                      r'since it passed at \d\d:\d\d$')
            Path(root, 'build/linux-asan/build.ninja').write_text('more')
            self.assertRegex(record.deps_again(root), r'^linux-asan was configured since it '
                                                      r'passed at \d\d:\d\d \(')
            Path(root, 'build/linux-gcc/build.ninja').unlink()
            self.assertIn('linux-asan, linux-gcc were', record.deps_again(root))
            with patch.object(record.time, 'time', return_value=time.time() + 90000):
                self.assertIn('over a day old', record.deps_again(root))


class Script(unittest.TestCase):
    def test_a_passing_deps_says_what_it_left_out(self):
        skip = '    [skip] deps: a thing: a reason'
        printed = io.StringIO()
        with patch.object(check, 'run', return_value=(0, '$ x\n==> deps\n%s\n' % skip, 1.0)), \
                contextlib.redirect_stdout(printed):
            self.assertTrue(gate.gate_script('deps', ['x']))
        self.assertEqual(printed.getvalue().splitlines(), ['[ok] deps (1.0 s)', skip])

    def test_a_release_check_that_checked_nothing_says_why(self):
        skip = '[skip] release bench: a component of kind tool has no release check'
        printed = io.StringIO()
        with patch.object(check, 'run', return_value=(0, '$ x\n%s\n' % skip, 1.0)), \
                contextlib.redirect_stdout(printed):
            self.assertTrue(gate.gate_script('release bench', ['x']))
        self.assertIn(skip, printed.getvalue().splitlines())

    def test_a_standalone_build_s_tests_have_the_settings_of_every_other_run(self):
        for cmd, of_a_test in ((['ctest', '--test-dir', 'b'], True), (['cmake'], False)):
            with patch.object(check, 'run', return_value=(0, '$ x\n', 1.0)) as run, \
                    contextlib.redirect_stdout(io.StringIO()):
                self.assertTrue(gate.gate_script('x', cmd))
            env = run.call_args.kwargs.get('env') or {}
            self.assertEqual((env.get('PYTHONUNBUFFERED'), 'vtr-t-' in env.get('TMPDIR', '')),
                             ('1', True) if of_a_test else (None, False))


class HeaderSet(gate_fakes.Alone):
    """A header set (cmake/registry.json's header_sets) gates through its covering
    component's tests, on the hosted presets, with its own release check."""

    def test_the_gate_finds_it_in_the_registry(self):
        args = argparse.Namespace(component='hs', presets=None, base=None, no_fix=True,
                                  only='tests', standalone=False)
        out = io.StringIO()
        sets = {'hs': ('platforms/hs', 'app')}
        with patch.object(check, 'component_dir', return_value=None), \
                patch.object(check.registry, 'header_set', side_effect=sets.get), \
                patch.object(gate, 'gate_component', return_value=True) as comp, \
                contextlib.redirect_stdout(out):
            self.assertEqual(gate.cmd_gate(args), 0, out.getvalue())
            self.assertEqual(comp.call_args.args[:2], ('hs', 'platforms/hs'))
            args.component = 'nothing'
            self.assertEqual(gate.cmd_gate(args), 1)
        self.assertIn("no component 'nothing'", out.getvalue())
        self.assertNotIn('is a tool', out.getvalue())

    def test_a_tool_s_name_is_refused_with_what_tests_the_tool(self):
        tree = tempfile.TemporaryDirectory()
        self.addCleanup(tree.cleanup)
        root = os.path.realpath(tree.name)
        for path in ('tools/kit/CMakeLists.txt', 'tools/kit/include/vtr/kit/a.hpp',
                     'tools/kit/include/vtr/kit/b.hpp', 'tools/tests/test_plain_one.py',
                     'tools/plain/x.py', 'tools/bare/x.py'):
            os.makedirs(os.path.dirname(os.path.join(root, path)), exist_ok=True)
            with open(os.path.join(root, path), 'w', encoding='utf-8') as f:
                f.write(path)
        subprocess.run(['git', 'init', '-q', root], check=True)
        dirs = {'linux-gcc': {'kit_test': 'tools/kit', 'x_test': 'tools/kitchen'},
                'windows-clang': {'kit_test': 'tools/kit', 'kit_win': 'tools/kit'}}

        def refused(name, changed=()):
            out = io.StringIO()
            with patch.object(gate, 'ROOT', root), \
                    patch.object(listing, 'dirs_of_tests', side_effect=dirs.get), \
                    patch.object(check, 'absent_here', side_effect='windows-clang'.__eq__), \
                    patch.object(gate, 'changed_since_main', return_value=set(changed)), \
                    contextlib.redirect_stdout(out):
                status = gate_checks.cmd_precheck(argparse.Namespace(component=name))
            self.assertEqual(status, check.DID_NOT_RUN)
            return out.getvalue().splitlines()[1:]
        self.assertEqual(refused('kit'), [
            '  tools/kit is a tool, without a gate. What tests it, and what its headers reach:',
            '    tools/check.py test -p linux-gcc,linux-clang kit_test',
            '    tools/check.py test -p windows-clang kit_test,kit_win (its toolchain is not '
            'installed here)',
            '    tools/check.py affected-tests --names vtr/kit/a.hpp,vtr/kit/b.hpp'])
        self.assertTrue(refused('kit', ['tools/kit/include/vtr/kit/b.hpp'])[-1].endswith(
            '--names vtr/kit/b.hpp'))
        self.assertEqual(refused('plain'), [
            '  tools/plain is a tool, without a gate. What tests it:',
            '    python3 -m unittest tools/tests/test_plain_one.py'])
        self.assertEqual(refused('bare'), [
            '  tools/bare is a tool, without a gate, and no test has its name'])
        self.assertEqual(refused(''), [])
        # The gate says it too.
        with patch.object(gate, 'tool_tests', return_value=['  that line']), \
                contextlib.redirect_stdout(io.StringIO()) as out:
            self.assertEqual(gate.cmd_gate(argparse.Namespace(component='nosuch')), 1)
        self.assertIn('\n  that line\n', out.getvalue())

    def test_its_tests_are_the_covering_components_on_the_hosted_presets(self):
        out = io.StringIO()
        with patch.object(check.registry, 'header_set', return_value=('platforms/hs', 'app')), \
                patch.object(gate, 'gate_tests_on', return_value=True) as tests, \
                patch.object(gate, 'gate_script', return_value=True) as script, \
                patch.object(check, 'ensure_configured', return_value=True), \
                contextlib.redirect_stdout(out):
            self.assertTrue(gate.gate_component('hs', 'platforms/hs', None,
                                                 {'tests', 'release', 'standalone'}))
        self.assertEqual([c.args for c in tests.call_args_list],
                         [('linux-gcc', 'app', 0), ('linux-clang', 'app', 0)])
        # Its own release check; no standalone build (it has no CMakeLists.txt).
        self.assertEqual([c.args[0] for c in script.call_args_list], ['release hs'])
        self.assertIn('--only', script.call_args.args[1])
        self.assertEqual(script.call_args.args[1][-1], 'hs')


class Standalone(unittest.TestCase):
    def run_component(self, skip, steps=('standalone',)):
        out = io.StringIO()
        with patch.object(gate, 'standalone_skip', return_value=skip), \
                patch.object(gate, 'gate_script', return_value=True) as script, \
                patch.object(gate, 'gate_tests_on', side_effect=AssertionError), \
                patch.object(check, 'ensure_configured', return_value=True), \
                contextlib.redirect_stdout(out):
            ok = gate.gate_component('tcp', 'libraries/net/tcp', None, set(steps))
        return ok, out.getvalue(), script

    def test_a_skipped_standalone_step_builds_nothing(self):
        ok, out, script = self.run_component('no CMake file it reads changed')
        self.assertTrue(ok)
        script.assert_not_called()
        self.assertIn('[skip] standalone tcp: no CMake file it reads changed', out)

    def run_build(self, own, passes=True, cdir='libraries/net/tcp'):
        """standalone_build's (result, output, {label: command})."""
        out = io.StringIO()
        with patch.object(gate, 'gate_script', return_value=passes) as script, \
                patch.object(check, 'drop_foreign_cache'), \
                patch.object(gate.gate_reach, 'own_work', return_value=own), \
                contextlib.redirect_stdout(out):
            ok = gate.standalone_build('tcp', cdir)
        return ok, out.getvalue(), {c.args[0]: c.args[1] for c in script.call_args_list}

    OWN = gate.gate_reach.OwnWork(['libvtr_tcp.a', 'tcp_test'], ['tcp_test', 'tcp_x.y'],
                                   {'core': 4, 'ip': 8})

    def test_a_standalone_step_that_runs_configures_builds_and_tests_its_own(self):
        ok, out, ran = self.run_build(self.OWN)
        self.assertTrue(ok)
        self.assertEqual(list(ran), ['standalone configure tcp', 'standalone build tcp',
                                     'standalone tests tcp'])
        self.assertEqual(ran['standalone build tcp'][3:],
                         ['--target', 'libvtr_tcp.a', 'tcp_test'])
        self.assertEqual(ran['standalone tests tcp'][-2:], ['-R', r'^(tcp_test|tcp_x\.y)$'])
        self.assertIn('standalone tcp: 12 programs of 2 required components not built or run '
                      '(core 4, ip 8)', out)

    def test_everything_is_built_when_its_own_targets_cannot_be_told(self):
        ok, out, ran = self.run_build(None)
        self.assertTrue(ok)
        self.assertEqual(len(ran['standalone build tcp']), 3)
        self.assertNotIn('-R', ran['standalone tests tcp'])
        self.assertIn('building all', out)

    def test_a_component_with_nothing_to_build_is_only_configured(self):
        ran = self.run_build(gate.gate_reach.OwnWork([], [], {}))[2]
        self.assertEqual(list(ran), ['standalone configure tcp'])

    def test_a_failed_configure_fails_the_step_and_ends_it(self):
        ok, _, ran = self.run_build(self.OWN, passes=False)
        self.assertFalse(ok)
        self.assertEqual(list(ran), ['standalone configure tcp'])

    def test_a_windows_component_s_targets_stay_the_library(self):
        _, out, ran = self.run_build(self.OWN, cdir='hal/windows/tcp')
        self.assertEqual(ran['standalone build tcp'][-2:], ['--target', 'vtr_tcp'])
        self.assertEqual(out, '[note] standalone tcp: only its library is built; its tests are '
                              'windows-clang\'s\n')

    def test_a_windows_component_builds_its_own_library_with_the_windows_toolchain(self):
        steps = gate.standalone_steps('a-b', 'hal/windows/a-b', 'b')
        self.assertEqual([label for label, _ in steps], ['configure', 'build'])
        configure, build = [cmd for _, cmd in steps]
        self.assertTrue(any(a.startswith('-DCMAKE_TOOLCHAIN_FILE=')
                            and a.endswith('windows-x86_64.cmake') for a in configure))
        self.assertFalse(any('g++' in a for a in configure))
        self.assertEqual(build[-2:], ['--target', 'vtr_a_b'])

    def test_any_other_component_builds_everything_with_gcc(self):
        steps = dict(gate.standalone_steps('uring', 'hal/linux/uring', 'b'))
        self.assertIn('-DCMAKE_CXX_COMPILER=/usr/bin/g++-14', steps['configure'])
        self.assertEqual(steps['build'], ['cmake', '--build', 'b'])
        self.assertIn('ctest', steps['tests'])

    def test_the_standalone_tests_leave_out_the_interop_runner_and_the_lab(self):
        tests = dict(gate.standalone_steps('quic', 'libraries/net/quic', 'b'))['tests']
        self.assertEqual(tests[tests.index('-LE') + 1], '^(netns|qemu|interop-runner)$')
        self.assertIn('--no-tests=error', tests)  # ctest passes a selection of none otherwise

    def test_steps_left_out_do_not_run(self):
        ok, out, script = self.run_component(None, steps=('release',))
        self.assertEqual([c.args[0] for c in script.call_args_list], ['release tcp'])


class Changed(gate_fakes.Alone):
    """`gate --changed`: which components and steps cmd_gate runs for a set of changes."""

    OWNERS = {'libraries/net/tcp/': ('tcp', 'libraries/net/tcp'),
              'libraries/net/ip/': ('ip', 'libraries/net/ip')}

    def owner(self, path):
        return next((o for d, o in self.OWNERS.items() if path.startswith(d)), None)

    OWN = set(gate.GATE_STEPS) - {'release'}  # that one is precheck's

    def run_gate(self, files, needs=(), **kw):
        """(status, output, {component: its steps}, whether the probe was built)."""
        args = argparse.Namespace(component=None, changed=True, presets=None, base=None,
                                  no_fix=True, only=None, standalone=False, slowest=None)
        vars(args).update(kw)
        out = io.StringIO()
        with patch.object(gate, 'changed_since_main', return_value=files), \
                patch.object(gate, 'component_of', side_effect=self.owner), \
                patch.object(gate, 'dependents', return_value=set(needs)), \
                patch.object(gate, 'gated_dirs', side_effect=lambda names: {
                    n: 'libraries/net/' + n for n in names}), \
                patch.object(check, 'cmd_lint', return_value=0) as lint, \
                patch.object(gate, 'gate_script', return_value=True) as script, \
                patch.object(gate, 'gate_component', return_value=True) as comp, \
                patch.object(check, 'hosted_components', return_value=[]), \
                patch.object(check, 'build', return_value=True) as build, \
                contextlib.redirect_stdout(out):
            result = gate.cmd_gate(args)
        self.lint, self.deps = lint.call_count, script.call_count
        return (result, out.getvalue(), {c.args[0]: c.args[3] for c in comp.call_args_list},
                build.called)

    def test_early_leaves_out_the_probes_that_the_change_does_not_reach(self):
        for path, probed in (('src/a.cpp', True), ('tests/a.cpp', False)):
            with patch.object(gate_checks, 'prechecks', return_value=[]) as prechecks:
                result, out, ran, _ = self.run_gate({'libraries/net/tcp/' + path}, only='early')
            self.assertEqual((result, ran), (
                0, {'tcp': {'precheck', 'standalone', 'careless'}}), out)
            self.assertEqual(prechecks.call_args.args[4], probed, path)

    def test_the_components_with_a_changed_file_are_gated(self):
        result, out, ran, probe = self.run_gate({'libraries/net/tcp/src/a.cpp', 'PLAN.md'})
        self.assertEqual(result, 0, out)
        self.assertEqual(ran, {'tcp': self.OWN})
        self.assertTrue(probe)
        self.assertEqual((self.lint, self.deps), (1, 1))
        self.assertIn('what the change reaches passed (for an open batch: a finished item '
                      'needs `gate NAME`)', out)
        self.assertNotIn('all steps passed', out)

    def test_a_component_with_changed_documents_only_runs_no_test(self):
        _, out, ran, probe = self.run_gate({'libraries/net/tcp/README.md',
                                            'libraries/net/ip/tests/a_test.cpp'})
        self.assertEqual(ran, {'tcp': self.OWN - {'tests'}, 'ip': self.OWN})
        self.assertFalse(probe)
        self.assertIn('[skip] tests tcp: only its documents or mutation specs changed', out)
        self.assertIn('[skip] freestanding link probe: only documents and tests/', out)

    def test_a_branch_that_changed_no_component_is_linted_and_checked(self):
        result, out, ran, probe = self.run_gate({'plan/tools.md'})
        self.assertEqual((result, ran, probe), (0, {}, False), out)
        self.assertEqual((self.lint, self.deps), (1, 1))

    def test_what_it_does_not_gate_is_said(self):
        out = self.run_gate({'libraries/net/ip/src/a.cpp', 'cmake/vtr.cmake'},
                            needs={'tcp', 'ip', 'udp'})[1]
        self.assertIn('cmake/vtr.cmake changed, which every component is built with', out)
        self.assertIn('not gated, though they require one of these: tcp, udp (', out)
        # The outer tier tests the changed components alone, so neither note may name it.
        self.assertNotIn('ci.sh outer', out)
        self.assertIn('are not gated (`tools/ci.sh last-line` tests them)', out)
        self.assertIn('(before the last line only `tools/check.py test --dependents ip` '
                      'runs their tests)', out)

    def test_nothing_runs_when_git_cannot_tell_or_a_component_is_named(self):
        for changed, kw in ((None, {}), (set(), {'component': 'tcp'})):
            result, out, ran, _ = self.run_gate(changed, **kw)
            self.assertEqual((result, ran, self.lint), (check.DID_NOT_RUN, {}, 0), out)
            self.assertIn('[FAIL] gate --changed', out)

    def test_a_gate_by_name_leaves_nothing_out(self):
        _, out, ran, probe = self.run_gate({'libraries/net/tcp/README.md'}, component='tcp',
                                           changed=False)
        self.assertEqual(ran, {'tcp': self.OWN})
        self.assertTrue(probe)
        self.assertIn('all steps passed', out)


class Owners(Fixture):
    def test_a_file_belongs_to_the_component_whose_directory_holds_it(self):
        def of(path):
            return gate.component_of(path, self.root)
        self.assertEqual(of('libraries/core/a/src/x/y.cpp'), ('a', 'libraries/core/a'))
        self.assertEqual(of('libraries/core/a/gone.cpp'), ('a', 'libraries/core/a'))
        for path in ('libraries/core/README.md', 'libraries/core/none/a.cpp', 'PLAN.md'):
            self.assertIsNone(of(path), path)
        with patch.object(check.registry, 'header_sets', return_value=('hs',)), \
                patch.object(check.registry, 'header_set', return_value=('platforms/hs', 'a')):
            self.assertEqual(of('platforms/hs/include/a.hpp'), ('hs', 'platforms/hs'))

    def test_dependents_are_found_through_others(self):
        needs = {'a': {'b'}, 'b': {'c'}, 'c': set(), 'd': set()}
        with patch.object(check, 'components', return_value=[
                (n, n, [], '-') for n in needs]), \
                patch.object(gate, 'cmake_dep_names', side_effect=needs.get):
            self.assertEqual(gate.dependents(['c']), {'a', 'b'})
            self.assertEqual(gate.dependents(['a']), set())


class InteropAndSlowest(unittest.TestCase):
    """gate_tests_on over a ctest listing of a component with interop runner cases."""

    RUN = ('1/2 Test #1: quic_test .....   Passed    0.50 sec\n'
           '2/2 Test #2: quic_runner_a ...   Passed   12.25 sec\n'
           '100% tests passed, 0 tests failed out of 2\n')
    limit = 60.0  # the runner's case's

    def test_a_test_near_its_time_limit_is_marked(self):
        self.limit = 16.3
        self.assertIn('    [note] over three quarters of its time limit, so it fails on a busier '
                      'machine: quic_runner_a 12.2 of 16 s\n', self.gate('linux-gcc', None)[1])
        self.limit = 16.4  # of which 12.25 is less
        self.assertNotIn('three quarters', self.gate('linux-gcc', None)[1])

    def gate(self, preset, changed, slowest=0):
        prefix = '%s/build/%s/vtr/quic/' % (check.ROOT, preset)

        def test(name, labels, limit):
            return {'name': name, 'command': [prefix + 'quic_hq'],
                    'properties': [{'name': 'LABELS', 'value': labels},
                                   {'name': 'TIMEOUT', 'value': limit}]}
        listing = json.dumps({'tests': [
            test('quic_test', ['build-target:quic_test'], 0.6),
            test('quic_runner_a', ['interop-runner', 'uring'], self.limit)]})
        out = io.StringIO()
        with patch.object(check, 'ensure_configured', return_value=True), \
                patch.object(gate, 'changed_since_main', return_value=changed), \
                patch.object(check.subprocess, 'run', return_value=subprocess.CompletedProcess(
                    [], 0, listing, '')), \
                patch.object(check.cmake_tests, 'test_dirs', return_value={}), \
                patch.object(check, 'run', return_value=(0, self.RUN, 0.0)) as run, \
                patch.object(check, 'build', return_value=True), \
                contextlib.redirect_stdout(out):
            self.assertTrue(gate.gate_tests_on(preset, 'quic', slowest))
        # The settings of `check.py test`.
        self.assertEqual(run.call_args.kwargs['env']['PYTHONUNBUFFERED'], '1')
        command = run.call_args.args[0]
        return command[command.index('-R') + 1], out.getvalue()

    def test_the_runner_s_cases_run_on_gcc_when_the_quic_path_changed(self):
        for changed in ({'libraries/net/quic/src/a.cpp'}, None):
            selected, out = self.gate('linux-gcc', changed)
            self.assertEqual(selected, '^(quic_test|quic_runner_a)$')
            self.assertNotIn('[skip]', out)

    def test_they_are_left_out_and_counted_otherwise(self):
        for preset, changed in (('linux-clang', {'libraries/net/quic/src/a.cpp'}),
                                ('linux-gcc', {'libraries/net/tcp/src/a.cpp'})):
            selected, out = self.gate(preset, changed)
            self.assertEqual(selected, '^(quic_test)$')
            self.assertIn('[skip] tests %s quic: 1 interop-runner cases: ' % preset, out)

    def test_slowest_names_the_slowest_first(self):
        out = self.gate('linux-gcc', None, slowest=2)[1]
        self.assertIn('  slowest: quic_runner_a 12.2 s, quic_test 0.5 s\n', out)
        self.assertNotIn('slowest', self.gate('linux-gcc', None)[1])

    def test_a_test_of_a_minute_is_marked_on_every_preset(self):
        run = self.RUN.replace('12.25', '60.00').replace('0.50', '59.99')
        for preset in ('linux-gcc', 'linux-asan'):
            with patch.object(self, 'RUN', run):
                out = self.gate(preset, None)[1]
            self.assertIn('[note] over a minute, which is a defect to fix (shrink or split '
                          'it): quic_runner_a 60 s\n', out)
        self.assertNotIn('over a minute', self.gate('linux-gcc', None)[1])


class Precheck(unittest.TestCase):
    def precheck(self, component='tcp', failing=(), changed=(), tree=False):
        """(status, output, the labels of what ran)."""
        ran = []

        def scripts(some):
            ran.extend('precheck ' + label for label, _ in some)
            self.scripts = dict(some)
            return lambda: [label for label, _ in some if 'precheck ' + label in failing]

        def tidy(units, others, looked):
            ran.append(('tidy', others))
            return 'tidy' not in failing

        def frames(names, dirs, looked):
            ran.append(('frames', *names))
            return 'frames' not in failing

        def build(preset, targets):
            self.assertEqual(targets, ['vtr_freestanding_probe', 'freestanding_link_probe'])
            ran.append(preset)
            return preset not in failing

        def lint(args):
            self.assertTrue(args.format_only and not args.fix)
            self.assertEqual(args.base, 'origin/main')
            ran.append('lint')
            return 1 if 'lint' in failing else 0

        def coverage(units):
            ran.append(units)
            return 'coverage' not in failing
        out = io.StringIO()
        dirs = {'tcp': 'libraries/net/tcp', 'app': 'examples/app', 'uring': 'hal/linux/uring'}
        with patch.object(early_checks, 'side_by_side', side_effect=scripts), \
                patch.object(early_checks, 'tidy', side_effect=tidy), \
                patch.object(early_checks, 'frames', side_effect=frames), \
                patch.object(early_checks, 'left_lines', side_effect=lambda n, d, c, looked: [
                    *looked.left, 'x: y']), \
                patch.object(gate, 'unjudged_entries', side_effect=lambda mark: [
                    mark + ' entries'] if 'entries' in failing else []), \
                patch.object(check, 'tidy_units', side_effect=lambda files: [
                    f for f in files if f.endswith('.cpp')] + ['t.cpp'] * any(
                        f.endswith('.hpp') for f in files)), \
                patch.object(check, 'configured_here', return_value=True), \
                patch.object(check, 'refreshed', side_effect=lambda preset: (
                    'refresh ' + preset) not in failing), \
                patch.object(check, 'component_dir', side_effect=dirs.get), \
                patch.object(check, 'build', side_effect=build), \
                patch.object(check, 'cmd_lint', side_effect=lint), \
                patch.object(check, 'changed_files', side_effect=lambda base: list(
                    changed) if base == 'origin/main' else self.fail(base)), \
                patch.object(gate.merge_base, 'with_main', return_value=('x', 'origin/main')), \
                patch.object(gate_checks, 'tidy_coverage', side_effect=coverage), \
                patch.object(check, 'ensure_configured', return_value=True), \
                patch.object(gate, 'changed_since_main', return_value=set(changed)), \
                contextlib.redirect_stdout(out):
            status = gate_checks.cmd_precheck(argparse.Namespace(component=component, tree=tree))
        return status, out.getvalue(), ran

    ALL = ['lint', 'precheck docs', 'precheck plan', 'precheck release', [], ('tidy', 0),
           ('frames', 'tcp'), 'qemu-cortex-m', 'qemu-riscv32']
    CHANGED = ['libraries/net/tcp/src/a.cpp', 'libraries/net/ip/src/a.cpp', 'a.md']

    def test_every_check_runs(self):
        status, out, ran = self.precheck(changed=self.CHANGED)
        self.assertEqual((status, ran), (0, [
            *self.ALL[:3], 'precheck whole-tree source checks', 'precheck dependencies',
            'precheck release', ['libraries/net/tcp/src/a.cpp'], *self.ALL[5:]]))
        self.assertEqual(self.scripts['release'][-2:], ['--only', 'tcp'])
        self.assertIn('[skip] nothing to look at: usage guides (no file that it reads changed); ',
                      out)
        self.assertIn('; headers alone (no changed public header)\nnot looked at here, and a gate '
                      'does:\n    what judges the whole tree (indexes, decisions, boards, test '
                      'cases that matrices quote): tools/check.py precheck --tree\n    x: y\n'
                      'precheck tcp: passed what it looked at, which is no gate: '
                      'see the lines above\n', out)

    TREE = ['precheck ' + one for one in early_checks.TREE]

    def test_with_tree_what_judges_the_whole_tree_runs_too(self):
        _, out, ran = self.precheck(changed=self.CHANGED, tree=True)
        self.assertEqual([one for one in ran if one in self.TREE], self.TREE)
        self.assertNotIn('precheck --tree', out)

    def test_tree_alone_runs_that_and_nothing_of_a_component(self):
        status, out, ran = self.precheck(None, changed=self.CHANGED, tree=True)
        self.assertEqual((status, ran), (0, self.TREE))
        self.assertIn('precheck --tree: passed; of a component it says nothing', out)
        status, out, ran = self.precheck(None, changed=['a.md'], tree=True)
        self.assertEqual((status, ran), (0, self.TREE[:2]))
        self.assertIn('[skip] nothing to look at: boards (no file that it reads changed); test ',
                      out)
        self.assertNotIn('usage guides', out)
        status, out, _ = self.precheck(None, failing=self.TREE[1:2], tree=True)
        self.assertEqual((status, 'precheck --tree: FAILED (decisions)' in out), (1, True))

    def test_without_a_component_or_tree_it_is_refused_and_says_both(self):
        status, out, ran = self.precheck(None)
        self.assertEqual((status, ran), (check.DID_NOT_RUN, []))
        self.assertIn('tools/check.py precheck COMPONENT', out)
        self.assertIn('tools/check.py precheck --tree', out)

    def test_the_guides_are_left_to_the_release_check_when_there_is_one(self):
        guide = 'libraries/net/tcp/USAGE.md'
        _, _, ran = self.precheck(changed=[guide])
        self.assertIn('precheck release and usage guides', ran)
        self.assertNotIn('precheck usage guides', ran)
        self.assertEqual(self.scripts['release and usage guides'][-3:],
                         ['--only', 'tcp', '--guides'])
        _, _, ran = self.precheck('app', changed=[guide])
        self.assertIn('precheck usage guides', ran)

    def test_a_name_given_twice_is_looked_at_once(self):
        _, out, ran = self.precheck('tcp,tcp')
        self.assertEqual((ran, self.scripts['release'][-2:]), (self.ALL, ['--only', 'tcp']))
        self.assertIn('\nprecheck tcp: passed', out)

    def test_what_the_gate_makes_itself_is_left_to_it(self):
        with patch.object(early_checks, 'side_by_side', return_value=list) as scripts, \
                patch.object(early_checks, 'tidy') as tidy, \
                patch.object(early_checks, 'frames') as frames, \
                patch.object(check, 'cmd_lint', return_value=0), \
                patch.object(check, 'changed_files', return_value=[]), \
                patch.object(gate, 'changed_since_main', return_value=None), \
                patch.object(check, 'ensure_configured', return_value=True), \
                patch.object(check, 'refreshed', return_value=True):
            def ran(*gated):
                for one in (tidy, frames):
                    one.reset_mock()
                gate_checks.prechecks(['tcp'], {'tcp': 'libraries/net/tcp'}, 'main', True, False,
                                      gated)
                labels = [label for label, _ in scripts.call_args.args[0]]
                return tidy.called, frames.called, 'dependencies' in labels, 'docs' in labels
            self.assertEqual(ran(*gate.GATE_STEPS), (False, False, False, True))
            self.assertEqual(ran('precheck', 'standalone'), (True, True, True, True))
            self.assertEqual(ran('precheck', 'lint'), (False, True, True, True))

    def test_a_whole_gate_makes_the_checks_of_seconds_first_and_ends_with_one_that_fails(self):
        def ran(failing, passed=None):
            """(what failed, whether it ended there, what was made in its order)."""
            made = []

            def scripts(some):
                made.append([label for label, _ in some])
                return lambda: [one for one in failing if one in made[-1]]
            looked = early_checks.Looked(ends=True)
            with patch.object(early_checks, 'side_by_side', side_effect=scripts), \
                    patch.object(check, 'cmd_lint', return_value=int('lint' in failing)), \
                    patch.object(check, 'changed_files', return_value=[]), \
                    patch.object(check, 'build', side_effect=lambda preset, _: (
                        made.append(preset) or preset not in failing)), \
                    patch.object(gate, 'changed_since_main', return_value=None), \
                    patch.object(gate.deps_passed, 'passed', return_value=passed), \
                    patch.object(check, 'configured_here', return_value=False), \
                    patch.object(check, 'ensure_configured', return_value=True), \
                    patch.object(check, 'refreshed', return_value=True), \
                    contextlib.redirect_stdout(io.StringIO()):
                failed = gate_checks.prechecks(['tcp'], {'tcp': 'libraries/net/tcp'}, 'main',
                                               True, True, gate.GATE_STEPS, looked)
            return failed, looked.ended, made
        failed, ended, made = ran(['boards'])
        self.assertEqual((failed, ended, len(made)), (['boards'], True, 1))
        self.assertLessEqual({'docs', 'boards', 'dependencies', 'release and usage guides'},
                             set(made[0]))
        self.assertEqual(ran(['lint'])[:2], (['lint'], True))
        probes, first = list(gate_checks.PROBE_32_BIT), made[0]
        self.assertEqual(ran([]), ([], False, [first, [], *probes]))
        failed, ended, made = ran(probes[:1], passed='10:00')
        self.assertEqual((failed, ended), (['link probe ' + probes[0]], False))
        self.assertEqual(made[0], ['docs', 'indexes', 'plan', 'decisions', 'release'])

    def test_entries_without_a_verdict_are_noted_and_fail_nothing(self):
        status, out, _ = self.precheck(failing=['entries'])
        self.assertEqual((status, '[note] entries\n' in out), (0, True))

    def test_no_check_reads_the_manifest_of_a_failed_configure(self):
        for preset, there in (('linux-gcc', False), ('linux-clang', True), ('qemu-riscv32', True)):
            status, out, ran = self.precheck(failing=['refresh ' + preset])
            self.assertEqual((status, 'precheck release' in ran), (1, there))
            self.assertIn('FAILED (the configure of %s)' % preset, out)

    def test_it_names_the_other_components_that_the_branch_changed(self):
        changed = ['libraries/net/tcp/src/a.cpp', 'tools/check.py', 'hal/linux/uring/README.md',
                   'platforms/web-host/include/x.hpp', 'libraries/net/tcp/README.md']
        out = self.precheck(changed=changed)[1]
        self.assertIn('[note] the branch changed other components too, ', out)
        self.assertIn(': tools/check.py precheck tcp,', out)
        self.assertNotIn('tcp,tcp', out)
        self.assertIn('web-host\n', out)
        self.assertNotIn('[note]', self.precheck(changed=changed[:2])[1])

    def test_it_says_that_a_footprint_diff_is_due(self):
        with patch.object(gate_checks.footprint_due, 'due', return_value='[note] x') as due:
            status, out, _ = self.precheck(changed=['libraries/net/tcp/src/a.cpp'])
        self.assertEqual((status, due.call_args.args[1:]), (
            0, ('x', {'libraries/net/tcp/src/a.cpp'})))
        self.assertIn('[note] x\n', out)

    def test_every_probe_that_the_release_check_takes_as_evidence_is_built(self):
        cited = re.findall(r'(\w+_probe)\b', probe_checks.PROBES.pattern)
        self.assertEqual(len(cited), 2)
        self.assertEqual(sorted(gate_checks.PROBES), sorted(cited))

    def test_each_failure_fails_it_and_the_rest_still_runs(self):
        for one, label in (('precheck docs', 'docs'), ('lint', 'lint'),
                           ('coverage', 'tidy coverage'), ('precheck release', 'release'),
                           ('tidy', 'tidy'), ('frames', 'frames'),
                           ('qemu-riscv32', 'link probe qemu-riscv32')):
            status, out, ran = self.precheck(failing=[one])
            self.assertEqual((status, len(ran)), (1, len(self.ALL)), one)
            self.assertIn('precheck tcp: FAILED (%s)' % label, out)

    def test_the_changed_public_headers_of_the_component_are_compiled_alone(self):
        tcp = 'libraries/net/tcp/'
        changed = [tcp + 'include/vtr/tcp/' + n for n in ('a.hpp', 'gone.hpp', 'detail/d.hpp')]
        changed += [tcp + 'tests/t.hpp', 'libraries/net/ip/include/vtr/ip/a.hpp']
        with tempfile.TemporaryDirectory() as root, patch.object(gate_checks, 'ROOT', root):
            for f in changed:
                if 'gone' not in f:
                    Path(root, f).parent.mkdir(parents=True, exist_ok=True)
                    Path(root, f).write_text('')
            for answer, status in ((0, 0), (1, 1), (2, 0)):
                with patch.object(gate_checks.sweep, 'alone', return_value=answer) as alone:
                    got, out, ran = self.precheck(changed=changed)
                # and the names in the detail namespaces of all components are compared
                self.assertEqual((got, 'precheck detail names' in ran, ('tidy', 1) in ran), (
                    status, True, True))
                self.assertNotIn('headers alone (no changed', out)
                self.assertEqual(alone.call_args.args[0], [changed[0]])
                self.assertEqual('FAILED (headers alone)' in out, status == 1)
            with patch.object(gate_checks.sweep, 'alone', return_value=0):
                got, out, _ = self.precheck(changed=changed, failing=['precheck detail names'])
            self.assertEqual((got, 'FAILED (detail names)' in out), (1, True))
            with patch.object(gate_checks.sweep, 'alone') as alone:
                _, _, ran = self.precheck(changed=changed[1:])
            alone.assert_not_called()
            self.assertNotIn('precheck detail names', ran)

    def test_a_header_that_was_not_checked_fails_where_its_component_is_built(self):
        header = 'libraries/net/tcp/include/vtr/tcp/a.hpp'

        def answer(*args, unchecked):
            unchecked.append(header)
            return 2

        def told(units=(), tests=(), absent=(), unread=False):
            out = io.StringIO()
            with patch.object(gate_checks.sweep, 'alone', side_effect=answer), \
                    patch.object(gate_checks.sweep, 'units_of', side_effect=lambda root, p: [
                        (f, {}) for one, f in units if one == p]), \
                    patch.object(gate_checks.cmake_tests, 'test_dirs', side_effect=OSError
                                 if unread else lambda p, root: {
                                     d: d for one, d in tests if one == p}), \
                    patch.object(gate_checks, 'absent_here', side_effect=lambda p: p in absent), \
                    contextlib.redirect_stdout(out):
                ok = gate_checks.headers_alone([header])
            self.assertEqual('[FAIL] headers alone: not checked, though this machine builds'
                             in out.getvalue(), not ok)
            return ok
        self.assertTrue(told())
        self.assertTrue(told(unread=True))
        self.assertTrue(told(units=[('linux-gcc', 'libraries/net/tcp2/src/a.cpp')],
                             tests=[('linux-gcc', 'libraries/net/tcp2')]))
        self.assertFalse(told(units=[('qemu-riscv32', 'libraries/net/tcp/src/a.cpp')]))
        for where in ('libraries/net/tcp', 'libraries/net/tcp/tests'):
            tests = [('windows-clang', where)]
            self.assertFalse(told(tests=tests))
            self.assertTrue(told(tests=tests, absent=['windows-clang']))

    def test_the_probe_and_the_release_check_are_for_components_that_have_them(self):
        ran = self.precheck('uring')[2]
        self.assertIn('precheck release', ran)
        self.assertNotIn('qemu-riscv32', ran)
        self.assertNotIn('[skip] release', self.precheck('uring')[1])
        _, out, ran = self.precheck('app')
        self.assertNotIn('precheck release', ran)
        self.assertIn('[skip] release app: a component in examples/ has no such step', out)

    def test_an_unknown_component_runs_nothing(self):
        status, _, ran = self.precheck('tcp,none')
        self.assertEqual((status, ran), (check.DID_NOT_RUN, []))


class TidyCoverage(unittest.TestCase):
    def test_a_changed_source_without_a_compile_command_fails(self):
        with tempfile.TemporaryDirectory() as root:
            for preset, files in (('linux-clang', ['libraries/net/tcp/src/a.cpp']),
                                  ('qemu-cortex-m', ['hal/cortex_m/src/b.cpp'])):
                Path(root, 'build', preset).mkdir(parents=True)
                Path(root, 'build', preset, 'compile_commands.json').write_text(json.dumps(
                    [{'directory': root + '/build/' + preset, 'file': root + '/' + f}
                     for f in files]))

            def covered(*files):
                self.out = io.StringIO()
                with patch.object(gate_checks, 'ROOT', root), \
                        patch.object(check, 'ensure_configured', return_value=True), \
                        patch.object(check, 'build', return_value=True), \
                        contextlib.redirect_stdout(self.out):
                    return gate_checks.tidy_coverage(files)
            self.assertTrue(covered('libraries/net/tcp/src/a.cpp', 'hal/cortex_m/src/b.cpp'))
            self.assertFalse(covered('libraries/net/tcp/src/a.cpp', 'libraries/net/tcp/src/c.cpp'))
            self.assertIn('    libraries/net/tcp/src/c.cpp: register it', self.out.getvalue())

            # A source that must not compile: a test that compiles it itself says so.
            def labelled(path):
                Path(root, 'build', 'linux-clang', 'CTestTestfile.cmake').write_text(
                    'add_test(refused "true")\nset_tests_properties(refused PROPERTIES LABELS '
                    '"build-nothing;compiler-contract:%s")\n' % path)
                return covered('libraries/net/tcp/tests/x_refused.cpp')
            self.assertFalse(labelled(root + '/libraries/net/tcp/tests/other.cpp'))
            self.assertIn('x_refused.cpp: register it', self.out.getvalue())
            self.assertTrue(labelled(root + '/libraries/net/tcp/tests/x_refused.cpp'))


if __name__ == '__main__':
    unittest.main()
