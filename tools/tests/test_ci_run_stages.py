"""tools/ci/run.py's stages that find their own work (standalone, fuzz, format, tidy) refuse
to pass when they find nothing they expected. Each runs on a fixture tree with every program
it starts faked. Mutations: tools/tests/ci_run_mutations.json."""
import contextlib
import importlib.util
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import types
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]
_spec = importlib.util.spec_from_file_location('ci_run_stages_subject', ROOT / 'tools/ci/run.py')
run = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(run)


class Fixture(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = os.path.realpath(tmp.name)
        self.ran = []  # the commands run_capture was given
        self.targets = {}  # build directory: its `ninja -t targets all`
        stack = contextlib.ExitStack()
        self.addCleanup(stack.close)
        for name, value in (('ROOT', self.root), ('STATE', self.root + '/state'),
                            ('LOGS', self.root + '/logs'), ('run_capture', self.capture),
                            ('RUN', 'fixture-run')):  # the stages run inside one tier run
            stack.enter_context(patch.object(run, name, value))
        stack.enter_context(patch.dict(run._stat_cache, clear=True))
        stack.enter_context(patch.dict(run._dir_fp_cache, clear=True))
        stack.enter_context(patch.object(run.subprocess, 'run', self.fake_run))

    def write(self, rel, text=''):
        p = Path(self.root, rel)
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(text)
        return str(p)

    def capture(self, cmd, dl, cwd=None):
        self.ran.append(cmd)
        return True, ''

    def fake_run(self, cmd, **kwargs):
        if cmd[:2] == ['git', 'ls-files']:
            d = cmd[-1]
            files = [os.path.relpath(os.path.join(w, f), self.root)
                     for w, _, fs in os.walk(d) for f in fs]
            return subprocess.CompletedProcess(cmd, 0, '\n'.join(sorted(files)), '')
        if cmd[:2] == ['git', 'diff']:  # read as bytes, without text=True
            return subprocess.CompletedProcess(cmd, 0, b'', b'')
        if cmd[0] == 'ninja' and cmd[3:5] == ['-t', 'targets']:
            listed = self.targets.get(cmd[2], '')
            return subprocess.CompletedProcess(cmd, int(listed is None), listed or '', '')
        return subprocess.CompletedProcess(cmd, 0, '', '')


class Standalone(Fixture):
    """Components in libraries/x/: each with a CMakeLists.txt, some with src/."""

    def component(self, name, cmake='', srcs=(), targets=''):
        d = 'libraries/x/' + name
        self.write(d + '/CMakeLists.txt', cmake)
        for s in srcs:
            self.write(d + '/src/' + s, 'int x;\n')
        self.targets[os.path.join(self.root, 'build', 'standalone', name)] = targets
        self.manifest.append({'name': name, 'dir': os.path.join(self.root, d), 'deps': []})

    def setUp(self):
        super().setUp()
        self.manifest = []

    def stage(self, dry=False):
        self.write('build/linux-gcc/vtr-manifest.json', json.dumps(self.manifest))
        self.write('cmake/vtr.cmake')
        return run.as_result(run.stage_standalone(run.Deadline(600), False)) if not dry \
            else run.stage_standalone(run.Deadline(600), True)

    def builds(self):
        return [c[-1] for c in self.ran if c[0] == 'ninja']

    def test_a_compiled_library_builds_its_vtr_target(self):
        self.component('core-cache', 'vtr_library(NAME core-cache SOURCES src/a.cpp)', ['a.cpp'],
                       'vtr_core_cache: phony\n'
                       'CMakeFiles/vtr_core_cache.dir/src/a.cpp.o: CXX_COMPILER\n'
                       'core-cache_test: phony\n')
        r = self.stage()
        self.assertEqual((r.state, r.note), ('ok', '1 passed'))
        self.assertEqual(self.builds(), ['vtr_core_cache'])

    def test_a_header_only_library_passes_on_its_configure(self):
        self.component('hdr', 'vtr_library(NAME hdr HEADER_ONLY)', targets='hdr_test: phony\n')
        r = self.stage()
        self.assertEqual((r.state, r.note, self.builds()), ('ok', '1 passed', []))

    def test_one_compiled_only_in_an_image_is_header_only_here(self):
        # unwind: src/ holds the image's sources, and the host configure compiles none.
        self.component('unwind', 'if(VTR_FREESTANDING)\n  vtr_library(SOURCES src/abi.cpp)\n'
                       'else()\n  vtr_library(NAME unwind HEADER_ONLY)\nendif()\n', ['abi.cpp'])
        r = self.stage()
        self.assertEqual((r.state, self.builds()), ('ok', []))

    def assertRefused(self, name, said):
        r = self.stage()
        self.assertEqual((r.state, r.note), ('FAIL', '0 passed; failed: ' + name))
        log = Path(r.log).read_text()
        self.assertIn('%s has sources to compile (%s) and its configured tree has no target '
                      'vtr_%s' % (name, said, name), log)
        self.assertEqual(self.builds(), [])
        self.assertEqual(self.stage(dry=True), 1)  # not recorded as passed

    def test_sources_in_src_and_no_target_by_its_name_fail(self):
        # The defect: the target looked for was the component's own name.
        self.component('crypto', 'vtr_library(NAME crypto SOURCES src/aes.cpp)', ['aes.cpp'],
                       'crypto: phony\n')
        self.assertRefused('crypto', 'src/aes.cpp')

    def test_objects_compiled_from_src_and_no_target_fail(self):
        # The CMakeLists.txt can be header-only elsewhere; this configure compiles src/.
        self.component('mixed', 'if(A)\n vtr_library(SOURCES src/m.cpp)\nelse()\n HEADER_ONLY\n',
                       ['m.cpp'], 'CMakeFiles/vtr_other.dir/src/m.cpp.o: CXX_COMPILER\n')
        self.assertRefused('mixed', 'CMakeFiles/vtr_other.dir/src/m.cpp.o')

    def test_a_tree_ninja_cannot_list_fails(self):
        self.component('hdr', 'vtr_library(NAME hdr HEADER_ONLY)', targets=None)
        r = self.stage()
        self.assertEqual((r.state, r.note), ('FAIL', '0 passed; failed: hdr'))
        self.assertIn('ninja -t targets failed in %s/build/standalone/hdr' % self.root,
                      Path(r.log).read_text())

    def test_a_pass_recorded_before_the_repair_is_not_a_pass(self):
        self.component('crypto', 'vtr_library(NAME crypto SOURCES src/aes.cpp)', ['aes.cpp'],
                       'vtr_crypto: phony\n')
        self.write('build/linux-gcc/vtr-manifest.json', json.dumps(self.manifest))
        self.write('cmake/vtr.cmake')
        d = os.path.join(self.root, 'libraries/x/crypto')
        old = run.sha(run.dir_fingerprint(os.path.join(self.root, 'cmake')),
                      run.dir_fingerprint(d), [])
        ledger = run.Ledger('standalone')
        ledger.record('crypto', old)
        ledger.save()
        self.assertEqual(self.stage(dry=True), 1)
        self.assertEqual(self.stage().state, 'ok')
        self.assertEqual(self.stage(dry=True), 0)


class Fuzz(Fixture):
    def setUp(self):
        super().setUp()
        self.bdir = os.path.join(self.root, 'build', 'linux-fuzz')
        os.makedirs(self.bdir)
        stack = contextlib.ExitStack()
        self.addCleanup(stack.close)
        self.built = []  # the targets each build was given
        stack.enter_context(patch.object(run, 'stage_build', lambda *a, named=None:
                                         self.built.append(named and named())))
        stack.enter_context(patch.dict(os.environ, {'VTR_FUZZ_SECONDS': '1'}))

    def target(self, rel, corpus=None, binary=True):
        if binary:
            os.chmod(self.write('build/linux-fuzz/' + rel, '#!/bin/sh\n'), 0o755)
        if corpus is not None:
            self.write('build/linux-fuzz/' + rel + '.corpus', corpus + '\n')

    def stage(self):
        return run.as_result(run.stage_fuzz(run.Deadline(600), False))

    def test_a_built_target_runs_from_its_corpus(self):
        corpus = os.path.join(self.root, 'libraries/x/p/fuzz/corpus')
        os.makedirs(corpus)
        self.target('vtr/p/p_fuzz', corpus)
        r = self.stage()
        self.assertEqual((r.state, r.note), ('ok', '1 passed'))
        self.assertEqual([c[0] for c in self.ran], [os.path.join(self.bdir, 'vtr/p/p_fuzz')])
        self.assertIn('-max_total_time=1', self.ran[0])

    def test_only_the_fuzz_targets_are_built(self):
        # Every declared target, by the sidecar configure writes: built or not yet.
        self.target('vtr/p/p_fuzz', '')
        self.target('vtr/q/q_fuzz', '', binary=False)
        self.write('build/linux-fuzz/vtr/p/p_test', '')
        self.write('build/linux-fuzz/vtr/p/notes.corpus', '')
        run.stage_fuzz(run.Deadline(600), True)
        self.stage()
        self.assertEqual(self.built, [['p_fuzz', 'q_fuzz']] * 2)

    def test_many_targets_share_the_stage_s_time(self):
        with patch.object(run, 'JOBS', 8):
            self.assertEqual([run.fuzz_seconds(n, 20) for n in (0, 1, 72, 73, 144, 1000)],
                             [20, 20, 20, 18, 10, 5])  # 73: 10 rounds of 8 in 180 s
        with patch.object(run, 'JOBS', 2):
            self.assertEqual(run.fuzz_seconds(36, 20), 10)
        self.assertEqual(run.fuzz_seconds(1000, 1), 1)  # a smaller setting stands
        os.environ['VTR_FUZZ_SECONDS'] = '20'  # the setUp's patch.dict restores it
        with patch.object(run, 'JOBS', 8), patch.object(run, 'FUZZ_WALL', 0):
            self.target('vtr/p/p_fuzz', '')
            self.stage()
        self.assertIn('-max_total_time=5', self.ran[0])

    def test_in_the_last_line_the_targets_share_what_is_left_of_the_stage_s_share(self):
        os.environ['VTR_FUZZ_SECONDS'] = '20'
        for i in range(16):
            self.target('vtr/p/p%d_fuzz' % i, '')
        with patch.object(run, 'JOBS', 8), patch.object(run, 'AHEAD', ['fuzz']):
            run.as_result(run.stage_fuzz(run.Deadline(31), False))
        # 30 s, less the 10 s stop, over two rounds of eight; FUZZ_WALL's 180 s would give
        # 20 (outside a tier's run: test_many_targets_share_the_stage_s_time).
        self.assertIn('-max_total_time=10', self.ran[0])

    def test_a_tree_with_no_fuzz_binary_fails(self):
        r = self.stage()
        self.assertEqual((r.state, r.note), ('FAIL', 'no fuzz binary in build/linux-fuzz'))

    def test_a_declared_target_the_build_did_not_make_fails(self):
        self.target('vtr/p/p_fuzz', '')
        self.target('vtr/q/q_fuzz', '', binary=False)
        r = self.stage()
        self.assertEqual(r.state, 'FAIL')
        self.assertTrue(r.note.startswith('1 fuzz targets declared and not built: vtr/q/q_fuzz '),
                        r.note)
        self.assertEqual(self.ran, [])

    def test_a_corpus_that_is_not_there_fails_the_target(self):
        self.target('vtr/p/p_fuzz', os.path.join(self.root, 'gone'))
        r = self.stage()
        self.assertEqual((r.state, r.note), ('FAIL', '0 passed; failed: vtr/p/p_fuzz'))
        self.assertIn('the seed corpus %s is not a directory' % os.path.join(self.root, 'gone'),
                      Path(r.log).read_text())
        self.assertEqual(self.ran, [])


class Shares(Fixture):
    """The last line's stages after linux-gcc that are not presets run on their shares."""

    def test_libraries_build_alone_nearest_the_root_first_and_the_rest_are_named(self):
        manifest = [{'name': n, 'dir': os.path.join(self.root, 'libraries/x', n), 'deps': []}
                    for n in ('zz', 'aa', 'mm')]  # the manifest's order, not the names'
        for c in manifest:
            self.write(os.path.relpath(c['dir'], self.root) + '/CMakeLists.txt',
                       'vtr_library(NAME %s HEADER_ONLY)' % c['name'])
        self.write('build/linux-gcc/vtr-manifest.json', json.dumps(manifest))
        self.write('cmake/vtr.cmake')
        seen = []

        def capture(cmd, dl, cwd=None):
            seen.append(os.path.basename(cmd[2]))
            return (True, '') if len(seen) == 1 else (None, '')  # then the share ends
        with patch.object(run, 'run_capture', capture), patch.object(run, 'JOBS', 1):
            r = run.as_result(run.stage_standalone(run.Deadline(600), False))
        self.assertEqual(seen, ['zz', 'aa', 'mm'])
        self.assertEqual(r.state, 'left')
        self.assertEqual(r.unreached, ['standalone:libraries/x/aa', 'standalone:libraries/x/mm'])

    def stopped(self, name, dl, dry):
        self.given.append((name, round(dl.left()), dl))
        return run.Result('left', 'stopped')

    def test_each_one_gets_its_share_and_one_its_share_stopped_passes_named(self):
        self.write('build/linux-gcc/vtr-manifest.json', '[]')
        stages = ('tidy', 'boot-netns', 'release', 'packages', 'standalone', 'fuzz',
                  'interop-runner')
        for name in stages:
            self.given = []
            with patch.object(run, 'stage_tidy', lambda dl, dry: self.stopped('tidy', dl, dry)), \
                    patch.object(run, 'stage_standalone',
                                 lambda dl, dry: self.stopped('standalone', dl, dry)), \
                    patch.object(run, 'stage_fuzz',
                                 lambda dl, dry: self.stopped('fuzz', dl, dry)), \
                    patch.object(run, 'stage_preset',
                                 lambda p, s, dl, dry, **k: self.stopped('interop', dl, dry)), \
                    patch.object(run, 'run_cmd',
                                 lambda cmd, log, t, **k: self.given.append(
                                     (cmd[-1], round(t), None)) or (0, True)), \
                    patch.object(run, 'AHEAD', [name, 'linux-asan']):
                r = run.STAGES[name](run.Deadline(1000), False)
            weight = run.LAST_SHARES[name]
            expected = round(1000 * weight / (weight + 300)) - 10
            with self.subTest(stage=name):
                self.assertEqual(len(self.given), 1)
                self.assertLessEqual(abs(self.given[0][1] - expected), 1)
                self.assertEqual((r.state, r.unreached), ('ok', [name + ':not finished']))
                self.assertIn('stopped at its %d s share' % (expected + 10), r.note)

    def test_not_reached_is_what_neither_passed_nor_failed_by_group_once(self):
        ledger = run.Ledger('fixture')
        ledger.record('a/1', 'fp')
        units = [(k, 'fp', None) for k in ('a/1', 'b/1', 'c/1', 'c/2', 'a/2')]
        self.assertEqual(run.not_reached('x', units, ledger, ['b/1'], lambda k: k[0]),
                         ['x:c', 'x:a'])

    def test_outside_a_tier_s_run_a_stage_has_the_whole_deadline(self):
        self.given = []
        dl = run.Deadline(1000)
        with patch.object(run, 'stage_tidy', lambda dl, dry: self.stopped('tidy', dl, dry)), \
                patch.object(run, 'AHEAD', []):
            r = run.STAGES['tidy'](dl, False)
        self.assertIs(self.given[0][2], dl)
        self.assertEqual((r.state, r.unreached), ('left', []))


class NoSources(Fixture):
    """format and tidy list the tree with git: an empty list is not a clean tree."""

    def test_format_and_tidy_fail_when_git_lists_nothing(self):
        # tidy's imports, faked: without the refusal it goes on to find nothing to check.
        check = types.SimpleNamespace(TIDY_CROSS={}, TIDY_MACHINE={})
        contracts = types.SimpleNamespace(ast_sources=None)
        with patch.object(run, 'sources', lambda: []), \
                patch.dict(sys.modules, {'check': check, 'ci.tidy_contracts': contracts}):
            for stage in (run.stage_format, run.stage_tidy):
                r = run.as_result(stage(run.Deadline(600), False))
                self.assertEqual((r.state, r.note), ('FAIL', 'no sources listed by git ls-files'),
                                 stage.__name__)
                self.assertEqual(stage(run.Deadline(600), True), 'no sources listed')

    def test_format_checks_what_git_lists(self):
        self.write('libraries/x/a.cpp')
        with patch.object(run, 'sources', lambda: ['libraries/x/a.cpp']):
            r = run.as_result(run.stage_format(run.Deadline(600), False))
        self.assertEqual((r.state, r.note), ('ok', '1 passed'))
        self.assertEqual(self.ran, [['clang-format-20', '--dry-run', '--Werror',
                                     'libraries/x/a.cpp']])


if __name__ == '__main__':
    unittest.main()
