"""tools/check.py: `test --like WORD`, `test --component-set A,B`, `test --changed`, the names of a
list that the preset does not have, `build --lib COMPONENT`, `lint --changed`, and a gate of several
components naming each one's failed steps. ctest, the builds and the component lookups are
mocked."""
import argparse
import contextlib
import io
from pathlib import Path
import sys
from types import SimpleNamespace
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import check  # noqa: E402
import gate  # noqa: E402
import gate_fakes  # noqa: E402

gate.deps_passed.passed = lambda root: None  # not what ran in this checkout
KNOWN = ['tls_test', 'tls_fuzz_replay', 'https_server_test', 'tcp_test', 'tcp_test_cubic',
         'x_test']
DIRS = {'tls_test': 'libraries/security/tls', 'tls_fuzz_replay': 'libraries/security/tls',
        'https_server_test': 'libraries/net/https', 'tcp_test': 'libraries/net/tcp',
        'tcp_test_cubic': 'libraries/net/tcp/tests', 'x_test': 'libraries/net/tcpx'}
COMPONENTS = {'tls': 'libraries/security/tls', 'tcp': 'libraries/net/tcp',
              'https': 'libraries/net/https', 'empty': 'libraries/core/empty'}
# What the CMake files of each preset add; on linux-gcc's a program was not found.
LISTED = {'linux-gcc': {*KNOWN, 'needs_program'}, 'kvm': {'tls_qemu', 'tcp_test'},
          'uefi': {'tls_qemu'}}


def test_args(**kw):
    a = argparse.Namespace(preset='linux-gcc', test=None, filter=None, like=None,
                           component_set=None, timeout=None)
    vars(a).update(kw)
    return a


class Select(unittest.TestCase):
    def run_cmd(self, known=KNOWN, configured_known=None, **kw):
        """cmd_test with every step a fake: (status, output, the names it ran, configures)."""
        ran, configures = [], []
        names = [known]

        def configure(cmd, log, **_):
            configures.append(cmd)
            if configured_known is not None:
                names[0] = configured_known
            return 0, '', 0.0
        out = io.StringIO()
        with patch.object(check, 'ensure_configured', return_value=True), \
                patch.object(check, 'refreshed', return_value=True), \
                patch.object(check, 'test_names', side_effect=lambda p: list(names[0])), \
                patch.object(check, 'every_listed_test', return_value=LISTED), \
                patch.object(check, 'component_dir', side_effect=COMPONENTS.get), \
                patch.object(check.cmake_tests, 'test_dirs', return_value=DIRS), \
                patch.object(check, 'run', side_effect=configure), \
                patch.object(check, 'find_tests', side_effect=lambda p, wanted: {
                    n: ([], {}) for n in wanted if n in names[0]}), \
                patch.object(check, 'planned_steps', return_value=3), \
                patch.object(check, 'build', return_value=True), \
                patch.object(check.test_jobs, 'jobs', return_value=1), \
                patch.object(check.preset_runs, 'side_by_side', return_value=False), \
                patch.object(check, 'run_one_test',
                             side_effect=lambda a, p, b, n, c, pr: ran.append(n) or 0), \
                contextlib.redirect_stdout(out):
            status = check.cmd_test(test_args(**kw))
        return status, out.getvalue(), ran, configures

    def test_like_runs_every_test_holding_the_word(self):
        status, out, ran, _ = self.run_cmd(like='TLS')
        self.assertEqual(status, 0, out)
        self.assertEqual(ran, ['tls_test', 'tls_fuzz_replay'])
        self.assertIn('test: 2 test(s) selected: tls_test, tls_fuzz_replay', out)
        status, out, ran, _ = self.run_cmd(like='nosuch')
        self.assertEqual(status, 1)
        self.assertIn('--like nosuch: no test of linux-gcc holds it', out)
        self.assertEqual(ran, [])

    def test_component_set_runs_the_components_tests_on_the_preset(self):
        # tcp's tests include the one its tests/ directory adds, not tcpx's; https_server
        # runs once though named twice.
        status, out, ran, _ = self.run_cmd(component_set='tcp,https', test='https_server_test')
        self.assertEqual(status, 0, out)
        self.assertEqual(ran, ['https_server_test', 'tcp_test', 'tcp_test_cubic'])
        # A component with no test on the preset is said, and the rest run.
        status, out, ran, _ = self.run_cmd(component_set='empty,tls')
        self.assertEqual(status, 0, out)
        self.assertIn('[skip] --component-set: empty has no test on linux-gcc', out)
        self.assertEqual(ran, ['tls_test', 'tls_fuzz_replay'])

    def test_component_set_refuses_an_unknown_component_and_a_filter(self):
        status, out, ran, _ = self.run_cmd(component_set='tcp,nosuch')
        self.assertEqual(status, 1)
        self.assertIn("no component 'nosuch'", out)
        self.assertEqual(ran, [])
        status, out, ran, _ = self.run_cmd(like='tcp', test='tcp_test', filter='zero window')
        self.assertEqual(status, 1)
        self.assertIn('FILTER applies to one TEST, not to --like', out)

    def dependents(self, built, price=(60, 60, 0), **kw):
        """run_cmd with --dependents: `built` is what the build tree says is built from them,
        `price` what a run of it takes."""
        import merge_cost
        with patch.object(check.reach, 'users_tests', return_value=built) as asked, \
                patch.object(merge_cost, 'one_run', return_value=price), \
                patch.object(check.own_tests, 'components',
                             return_value={n: d for n, d in COMPONENTS.items()}), \
                patch.object(check.sys, 'argv', ['check.py', 'test', '--dependents', 'tls']):
            result = self.run_cmd(dependents=kw.pop('of', 'tls'), **kw)
        return *result, asked

    def test_dependents_runs_the_tests_of_others_that_are_built_from_it(self):
        built = ['tls_test', 'https_server_test', 'tcp_test']
        status, out, ran, _, asked = self.dependents(built)
        self.assertEqual((status, ran), (0, ['https_server_test', 'tcp_test']), out)
        self.assertEqual(asked.call_args.args[1:], ('linux-gcc', ['libraries/security/tls']))
        self.assertIn('[note] --dependents: 2 tests of linux-gcc, likely 60 s to build (less by '
                      'what ccache has) and 60 s to run\n', out)
        # Of two components, neither's own; --component-set adds them.
        _, _, ran, _, _ = self.dependents(built, of='tls,tcp')
        self.assertEqual(ran, ['https_server_test'])
        _, _, ran, _, _ = self.dependents(built, of='tls,tcp', component_set='tcp')
        self.assertEqual(ran, ['tcp_test', 'tcp_test_cubic', 'https_server_test'])

    def test_dependents_over_the_limit_says_how_to_go_on_and_runs_nothing(self):
        built = ['https_server_test', 'tcp_test', 'tcp_test_cubic']
        status, out, ran, _, _ = self.dependents(built, price=(1000, 201, 2))
        self.assertEqual((status, ran), (check.DID_NOT_RUN, []))
        self.assertIn('likely 17 min to build (less by what ccache has) and 3 min to run, '
                      '2 of them never timed\n', out)
        self.assertIn('[REFUSED] test: likely over the 20 minutes for the end of a batch:\n'
                      '    tools/check.py test --yes --dependents tls\n'
                      '  or some of them, --component-set A,B: tcp 2, https 1\n', out)
        for more in ({'price': (1000, 200, 0)}, {'price': (1000, 201, 0), 'yes': True}):
            status, out, ran, _, _ = self.dependents(built, **more)
            self.assertEqual((status, ran), (0, built), out)
            self.assertNotIn('REFUSED', out)

    def test_users_runs_what_list_users_picks_at_its_price(self):
        import component_users
        import merge_cost

        def users(picked, price=(60, 60, 0), **kw):
            with patch.object(component_users, 'users_tests', side_effect=picked) as asked, \
                    patch.object(merge_cost, 'one_run', return_value=price), \
                    patch.object(check.own_tests, 'components', return_value=COMPONENTS), \
                    patch.object(check.sys, 'argv', ['check.py', 'test', '--users', 'tls']):
                return *self.run_cmd(users=kw.pop('of', 'tls'), **kw)[:3], asked
        status, out, ran, asked = users([['https_server_test'], ['x_test', 'https_server_test']],
                                        of='tls,tcp')
        self.assertEqual((status, ran), (0, ['https_server_test', 'x_test']), out)
        self.assertEqual([c.args for c in asked.call_args_list], [
            ('linux-gcc', 'tls', 'libraries/security/tls', check.ROOT),
            ('linux-gcc', 'tcp', 'libraries/net/tcp', check.ROOT)])
        self.assertIn('[note] --users: 2 tests of linux-gcc, likely 60 s to build', out)
        self.assertIn('test: 2 test(s) selected: https_server_test, x_test', out)
        status, out, ran, _ = users([['x_test']], price=(1200, 1, 0))
        self.assertEqual((status, ran), (check.DID_NOT_RUN, []))
        self.assertIn('    tools/check.py test --yes --users tls\n', out)
        for picked, kw, said in (([['x_test'], None], {'of': 'tls,tcp'}, ''),
                                 ([[]], {}, '[FAIL] no test to run'),
                                 ([], {'of': 'nosuch'}, "[FAIL] --users: no component 'nosuch'"),
                                 ([], {'test': 'x_test', 'filter': 'a'}, 'applies to one TEST')):
            status, out, ran, _ = users(picked, **kw)
            self.assertEqual((status, ran), (1, []))
            self.assertIn(said, out)

    def test_the_plan_of_dependents_is_their_price(self):
        status, out, ran, _, _ = self.dependents(['tcp_test'], price=(9000, 1, 0), plan=True)
        self.assertEqual((status, ran), (0, []))
        self.assertIn('likely 150 min to build', out)
        self.assertNotIn('plan tcp_test', out)

    def test_dependents_without_a_user_or_a_component(self):
        status, out, ran, _, _ = self.dependents(['tls_test'])
        self.assertEqual((status, ran), (1, []))
        self.assertIn('[skip] --dependents: no test of another component on linux-gcc is built '
                      'from tls\n', out)
        status, out, ran, _, _ = self.dependents(['tcp_test'], of='tls,nosuch')
        self.assertEqual((status, ran), (1, []))
        self.assertIn("[FAIL] --dependents: no component 'nosuch'", out)
        self.assertEqual(self.dependents(None)[::2], (1, [], unittest.mock.ANY))
        status, out, _, _, _ = self.dependents(['tcp_test'], test='x_test', filter='a case')
        self.assertEqual(status, 1)
        self.assertIn('FILTER applies to one TEST', out)

    def test_with_an_unknown_name_in_the_list_nothing_runs(self):
        for presets in ('linux-gcc', 'linux-gcc,kvm'):
            status, out, ran, _ = self.run_cmd(test='gone_test,tcp_test,no_test,x_test',
                                               preset=presets)
            self.assertEqual((status, ran), (2, []), out)
            self.assertEqual(out.splitlines()[-1], '[FAIL] nothing was run, as no preset runs '
                                                   'such a test: gone_test, no_test')
        status, out, ran, _ = self.run_cmd(test='gone_test')
        self.assertEqual((status, ran), (1, []))

    def test_a_divided_test_goes_by_its_name_without_the_number(self):
        parts = ['erase_test_%d' % n for n in range(1, 12)]
        known = [*sorted(parts), 'erase_test_x_1', 'erase_test_x_2', 'one_test_1', 'x_test',
                 'x_test_1', 'x_test_2']
        status, out, ran, configures = self.run_cmd(known=known, test='x_test,erase_test')
        self.assertEqual((status, ran, configures), (0, ['x_test', *parts], []), out)
        self.assertIn('[note] erase_test is divided into erase_test_1 to erase_test_11: all of '
                      'them\n', out)
        # A case: once, as each part's binary has them all when it runs without ctest.
        status, out, ran, _ = self.run_cmd(known=known, test='erase_test', filter='a disk')
        self.assertEqual((status, ran), (0, ['erase_test_1']), out)
        status, out, ran, _ = self.run_cmd(known=known, preset='linux-gcc,linux-clang',
                                           test='erase_test', filter='a disk')
        self.assertEqual((status, ran), (0, ['erase_test_1'] * 2), out)

    def test_an_unknown_name_of_a_list_is_answered_with_the_nearest(self):
        known = KNOWN + ['tls_hello_runs', 'tls_hallo']
        _, out, _, _ = self.run_cmd(known=known, test='tcp_test,tls_hello,tcp_tset')
        self.assertIn("named 'tls_hello' in linux-gcc; similar: tls_hello_runs, tls_hallo", out)
        self.assertIn("named 'tcp_tset' in linux-gcc; similar: tcp_test", out)

    def test_a_name_that_only_another_preset_has_is_left_out_and_named_last(self):
        status, out, ran, configures = self.run_cmd(test='tls_qemu,tcp_test,new_test',
                                                    configured_known=KNOWN + ['new_test'])
        self.assertEqual((status, ran, len(configures)), (0, ['tcp_test', 'new_test'], 1), out)
        self.assertEqual(out.splitlines()[-2:],
                         ['[skip] not run, no test of linux-gcc: tls_qemu (of kvm, uefi)',
                          '2 of 3 passed, 1 not in this preset'])
        status, out, ran, configures = self.run_cmd(test='tcp_test')
        self.assertEqual((status, ran, configures), (0, ['tcp_test'], []))
        self.assertNotIn(' of 1 passed', out)  # nothing was left out
        _, out, _, _ = self.run_cmd(test='tcp_test,needs_program')
        self.assertIn('needs_program (added on a condition that this build does not meet)\n', out)

    def test_a_list_of_which_nothing_is_left_fails(self):
        for names in ('tls_qemu', 'tls_qemu,needs_program', 'gone_test,tls_qemu'):
            status, out, ran, _ = self.run_cmd(test=names)
            self.assertEqual((status, ran), (1, []), out)
            self.assertEqual(out.splitlines()[-1],
                             '[FAIL] nothing to run: none of these is a test of linux-gcc')
            self.assertIn('tls_qemu is a test of kvm, uefi: tools/check.py test -p kvm', out)

    def test_changed_tests_the_components_whose_code_changed_on_both_compilers(self):
        def owner(path):
            return next(((n, d) for n, d in [*COMPONENTS.items(), ('host', 'platforms/host')]
                         if path.startswith(d + '/')), None)

        def run(*files, **kw):
            with patch.object(gate, 'changed_since_main', return_value=files or None), \
                    patch.object(gate, 'component_of', side_effect=owner), \
                    patch.object(gate.registry, 'header_set',
                                 side_effect={'host': ('platforms/host', 'https')}.get):
                return self.run_cmd(changed=True, **{'preset': None, **kw})
        status, out, ran, _ = run('libraries/net/tcp/src/a.cpp', 'libraries/security/tls/README.md',
                                  'platforms/host/a.hpp', 'PLAN.md')
        each = ['https_server_test', 'tcp_test', 'tcp_test_cubic']
        self.assertEqual((status, ran), (0, each * 2))
        self.assertIn('test --changed: 2 component(s): https, tcp; only documents changed of tls\n',
                      out)
        self.assertIn('[ok] linux-clang: 3 test(s)', out)
        # Named presets and tests are taken too.
        _, _, ran, _ = run('libraries/net/tcp/src/a.cpp', preset='linux-gcc', test='x_test')
        self.assertEqual(ran, ['x_test', 'tcp_test', 'tcp_test_cubic'])
        # Nothing to test, and no answer from git, are no pass.
        self.assertEqual(run('libraries/net/tcp/README.md')[::2], (2, []))
        self.assertEqual(run()[::2], (2, []))

    def test_no_test_at_all_fails(self):
        status, out, ran, _ = self.run_cmd()
        self.assertEqual(status, 1)
        self.assertIn('no test to run', out)


class BuildLib(unittest.TestCase):
    def run_build(self, lib, targets=()):
        out = io.StringIO()
        args = argparse.Namespace(preset='linux-gcc', targets=list(targets), keep_going=False,
                                  lib=lib)
        with patch.object(check, 'component_dir', side_effect=COMPONENTS.get), \
                patch.object(check.os.path, 'isdir',
                             side_effect=lambda p: not p.endswith('empty/src')), \
                patch.object(check, 'build', return_value=True) as build, \
                contextlib.redirect_stdout(out):
            status = check.cmd_build(args)
        return status, out.getvalue(), build

    def test_lib_builds_the_component_library_targets(self):
        status, out, build = self.run_build('tls,https', ['probe'])
        self.assertEqual(status, 0, out)
        build.assert_called_once_with('linux-gcc', ['probe', 'vtr_tls', 'vtr_https'], False)
        self.assertEqual(check.library_target('async-io'), 'vtr_async_io')

    def test_a_header_only_component_builds_nothing(self):
        status, out, build = self.run_build('empty')
        self.assertEqual(status, 0, out)
        self.assertIn('[skip] --lib empty: header-only', out)
        build.assert_not_called()

    def test_an_unknown_component_fails_before_any_build(self):
        status, out, build = self.run_build('tls,nosuch')
        self.assertEqual(status, 1)
        self.assertIn("--lib: no component 'nosuch'", out)
        build.assert_not_called()


class LintChanged(unittest.TestCase):
    def test_changed_lints_what_the_branch_changed_since_main(self):
        for extra, want in (({'changed': 'main'}, 'main'), ({'changed': 'v1'}, 'v1'),
                            ({'base': 'ci'}, 'ci')):
            args = argparse.Namespace(files=[], all=False, base=None, fix=False,
                                      format_only=True)
            vars(args).update(extra)
            with patch.object(check, 'changed_files', return_value=[]) as changed, \
                    patch.object(check, 'check_touched_specs', return_value=True), \
                    patch.object(gate, 'main_name', return_value='origin/main'), \
                    patch.object(check.merge_base, 'git', return_value=SimpleNamespace(
                        returncode=0)) as git, \
                    contextlib.redirect_stdout(io.StringIO()):
                self.assertEqual(check.cmd_lint(args), 0)
            want = 'origin/main' if want == 'main' else want  # the later of the two
            changed.assert_called_once_with(want)
            self.assertEqual([c.args[2] for c in git.call_args_list], [want])

    def test_on_a_clean_tree_it_takes_what_the_branch_committed(self):
        def linted(uncommitted):
            args = argparse.Namespace(files=[], all=False, base=None, fix=False,
                                      format_only=True)
            files = {None: uncommitted, 'origin/main': ['tools/a.py', 'tools/b.py']}
            with patch.object(check, 'changed_files', side_effect=files.get), \
                    patch.object(check, 'check_touched_specs', return_value=True), \
                    patch.object(gate, 'main_name', return_value='origin/main'), \
                    patch.object(check, 'lint_python', return_value=True) as python, \
                    contextlib.redirect_stdout(io.StringIO()):
                self.assertEqual(check.cmd_lint(args), 0)
            return python.call_args.args
        self.assertEqual(linted([]), (['tools/a.py', 'tools/b.py'], 'origin/main'))
        self.assertEqual(linted(['tools/a.py']), (['tools/a.py'], None))

    def test_the_option_defaults_to_main(self):
        with patch.object(sys, 'argv', ['check.py', 'lint', '--changed']), \
                patch.object(check, 'cmd_lint', return_value=0) as lint:
            check.main()
        self.assertEqual(lint.call_args.args[0].changed, 'main')


class GateFailedSteps(gate_fakes.Alone):
    def test_a_component_s_failed_steps_are_named(self):
        failed = []
        with patch.object(gate, 'gate_tests_on', side_effect=lambda p, *_, **__:
                          p != 'linux-clang'), \
                patch.object(gate, 'gate_script', return_value=False), \
                patch.object(check, 'ensure_configured', return_value=True), \
                patch.object(gate, 'standalone_skip', return_value=None), \
                patch.object(check, 'drop_foreign_cache'), \
                contextlib.redirect_stdout(io.StringIO()):
            ok = gate.gate_component('tcp', 'libraries/net/tcp', 'linux-gcc,linux-clang',
                                      set(gate.GATE_STEPS), False, failed)
        self.assertFalse(ok)
        self.assertEqual(failed, ['tests linux-clang', 'release', 'standalone'])

    def test_a_failed_release_or_standalone_step_alone_fails_the_component(self):
        for steps, want in (({'release'}, ['release']), ({'standalone'}, ['standalone'])):
            failed = []
            with patch.object(gate, 'gate_script', return_value=False), \
                    patch.object(check, 'ensure_configured', return_value=True), \
                    patch.object(gate, 'standalone_skip', return_value=None), \
                    patch.object(check, 'drop_foreign_cache'), \
                    contextlib.redirect_stdout(io.StringIO()):
                ok = gate.gate_component('tcp', 'libraries/net/tcp', None, steps, False,
                                          failed)
            self.assertFalse(ok, steps)
            self.assertEqual(failed, want)

    def test_a_test_the_build_left_unbuilt_fails_the_tests_step(self):
        ctest = '100% tests passed, 0 tests failed out of 1\n'
        for built in (True, False):
            with patch.object(check, 'ensure_configured', return_value=True), \
                    patch.object(check, 'run', return_value=(0, ctest, 0.0)), \
                    patch.object(check, 'component_tests',
                                 return_value=([('tcp_test', '/b/tcp_test', [])], built)), \
                    patch.object(check, 'build', return_value=True), \
                    contextlib.redirect_stdout(io.StringIO()):
                self.assertEqual(gate.gate_tests_on('linux-gcc', 'tcp'), built)

    def test_the_targets_a_selected_test_declares_are_built_with_it(self):
        # A script test of another component that runs this one's binary (malloc-shim's
        # malloc_shim_programs runs http_test) needs its own targets built too.
        ctest = '100% tests passed, 0 tests failed out of 2\n'
        tests = [('http_test', '/b/http_test', []),
                 ('malloc_shim_programs', '/b/http_test',
                  ['vtr_malloc_shim_preload', 'gheap_system_test'])]
        with patch.object(check, 'ensure_configured', return_value=True), \
                patch.object(check, 'run', return_value=(0, ctest, 0.0)), \
                patch.object(check, 'component_tests', return_value=(tests, True)), \
                patch.object(check, 'build', return_value=True) as build, \
                contextlib.redirect_stdout(io.StringIO()):
            self.assertTrue(gate.gate_tests_on('linux-gcc', 'http'))
        self.assertEqual(build.call_args_list[-1][0][1],
                         ['gheap_system_test', 'http_test', 'vtr_malloc_shim_preload'])

    def test_the_gate_s_line_per_component_names_them(self):
        def component(n, cdir, presets, steps, force, failed, slowest,
                      progress):
            if n == 'tcp':
                failed += ['tests linux-asan', 'release']
            return n != 'tcp'
        args = argparse.Namespace(component='core,tcp', presets=None, base='main',
                                  no_fix=True, only=None, standalone=False)
        out = io.StringIO()
        with patch.object(check, 'component_dir',
                          side_effect={'core': 'libraries/core/core',
                                       'tcp': 'libraries/net/tcp'}.get), \
                patch.object(check, 'cmd_lint', return_value=0), \
                patch.object(gate, 'gate_script', return_value=True), \
                patch.object(gate, 'gate_component', side_effect=component), \
                patch.object(check, 'hosted_components', return_value=[]), \
                patch.object(check, 'build', return_value=True), \
                contextlib.redirect_stdout(out):
            self.assertEqual(gate.cmd_gate(args), 1)
        self.assertIn('gate core: its steps passed\n', out.getvalue())
        self.assertIn('gate tcp: FAILED (tests linux-asan, release)\n', out.getvalue())


if __name__ == '__main__':
    unittest.main()
