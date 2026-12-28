"""Tidy uses supported profiles and invalidates analysis when its command changes."""
import importlib.util
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch
from unittest.mock import Mock

TOOLS = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(TOOLS))
SPEC = importlib.util.spec_from_file_location('ci_tidy_run', TOOLS / 'ci/run.py')
run = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(run)


class TidyResults(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        root = Path(self.tmp.name)
        bdir = root / 'build/linux-clang'
        bdir.mkdir(parents=True)
        (bdir / 'compile_commands.json').write_text('[]')
        self.files = ['libraries/first.cpp', 'libraries/second.cpp']
        (root / 'libraries').mkdir()
        for source in self.files:
            (root / source).write_text('int example;')
        self.addCleanup(patch.stopall)
        for name, value in [('ROOT', str(root)), ('STATE', str(root / 'state')),
                            ('LOGS', str(root / 'logs')), ('JOBS', 1), ('RUN', 'fixture-run')]:
            patch.object(run, name, value).start()
        patch.object(run, 'sources', return_value=self.files).start()
        patch.object(run, 'run_cmd', return_value=(0, False)).start()
        patch.object(run, 'cross_tidy_args', return_value=[]).start()
        patch('ci.tidy_contracts.ast_sources', return_value=(self.files, 3)).start()
        patch.object(run, 'tidy_units', return_value=[(f, 'stable') for f in self.files]).start()
        self.capture = patch.object(run, 'run_capture', return_value=(True, '')).start()

    def result(self):
        return run.as_result(run.stage_tidy(run.Deadline(30), False))

    def test_nonempty_success_then_unchanged_preserves_contract_count(self):
        result = self.result()
        self.assertEqual((result.state, result.note),
                         ('ok', '2 passed; 3 compiler contract tests current'))
        self.assertTrue(Path(result.log).is_file())
        self.assertEqual(result.detail, [])
        self.assertEqual(len(run.Ledger('tidy').data), 2)
        self.capture.reset_mock()
        result = self.result()
        self.assertEqual((result.state, result.note),
                         ('clean', 'unchanged; 3 compiler contract tests current'))
        self.capture.assert_not_called()

    def test_each_source_is_analyzed_once_from_its_first_command(self):
        root = Path(run.ROOT)
        bdir = root / 'build/linux-clang'
        entries = [{'directory': str(bdir), 'file': str(root / 'libraries/first.cpp'),
                    'command': 'c++ -DONE -c first.cpp'},
                   {'directory': str(bdir), 'file': '../../libraries/first.cpp',
                    'command': 'c++ -DTWO -c first.cpp'},  # the same source, by another name
                   {'directory': str(bdir), 'file': str(root / 'libraries/second.cpp'),
                    'command': 'c++ -c second.cpp'}]
        (bdir / 'compile_commands.json').write_text(json.dumps(entries))
        self.result()
        dbs = {c.args[0][2] for c in self.capture.call_args_list}
        self.assertEqual(len(dbs), 1)
        db = dbs.pop()
        self.assertNotEqual(db, str(bdir))
        kept = json.loads((Path(db) / 'compile_commands.json').read_text())
        self.assertEqual([e['command'] for e in kept],
                         ['c++ -DONE -c first.cpp', 'c++ -c second.cpp'])
        self.assertEqual(json.loads((bdir / 'compile_commands.json').read_text()), entries)

    def test_failed_analysis_retains_diagnostic_and_only_caches_passes(self):
        self.capture.side_effect = [(True, ''), (False, 'error: broken analysis')]
        result = self.result()
        self.assertEqual(result.state, 'FAIL')
        self.assertEqual(result.note, '1 passed; failed: linux-clang:libraries/second.cpp; '
                         '3 compiler contract tests current')
        self.assertIn('error: broken analysis', result.detail)
        self.assertIn('error: broken analysis', Path(result.log).read_text())
        self.assertEqual(list(run.Ledger('tidy').data), ['linux-clang:libraries/first.cpp'])

    def test_deadline_preserves_passed_and_unfinished_counts(self):
        self.capture.side_effect = [(True, ''), (None, '')]
        result = self.result()
        self.assertEqual((result.state, result.note),
                         ('left', '1 passed; 1 left; 3 compiler contract tests current'))
        self.assertTrue(Path(result.log).is_file())
        self.assertEqual(result.detail, [])
        self.assertEqual(list(run.Ledger('tidy').data), ['linux-clang:libraries/first.cpp'])

    def test_sources_nearest_the_root_go_first_and_the_rest_are_named_by_owner(self):
        root = Path(run.ROOT)
        files = ['libraries/net/http/src/a.cpp', 'libraries/core/core/src/b.cpp',
                 'libraries/net/http/src/c.cpp', 'tools/d.cpp']
        (root / 'build/linux-gcc').mkdir(parents=True)
        (root / 'build/linux-gcc/vtr-manifest.json').write_text(json.dumps([
            {'name': 'core', 'dir': str(root / 'libraries/core/core')},
            {'name': 'http', 'dir': str(root / 'libraries/net/http')}]))
        self.capture.side_effect = [(True, ''), (None, ''), (None, ''), (None, '')]
        with patch.object(run, 'sources', return_value=files), \
                patch('ci.tidy_contracts.ast_sources', return_value=(files, 3)), \
                patch.object(run, 'tidy_units', return_value=[(f, 'stable') for f in files]):
            result = self.result()
        self.assertEqual([c.args[0][4] for c in self.capture.call_args_list], [
            'libraries/core/core/src/b.cpp', 'libraries/net/http/src/a.cpp',
            'libraries/net/http/src/c.cpp', 'tools/d.cpp'])
        self.assertEqual(result.state, 'left')
        self.assertEqual(result.unreached, ['tidy:libraries/net/http', 'tidy:tools'])


class TidyMetadata(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name)
        self.bdir = self.root / 'build/linux-clang'
        self.bdir.mkdir(parents=True)
        self.src = 'libraries/example.cpp'
        (self.root / 'libraries').mkdir()
        (self.root / self.src).write_text('int x;')
        self.entry = dict(directory=str(self.root), file=self.src, output='a.o', command='c++')
        self.write_db()
        self.addCleanup(patch.stopall)
        patch.object(run, 'ROOT', str(self.root)).start()
        patch.object(run.subprocess, 'run', return_value=subprocess.CompletedProcess(
            [], 0, stdout='../../a.o: #deps 1\n    ../../libraries/example.cpp\n')).start()

    def write_db(self):
        (self.bdir / 'compile_commands.json').write_text(json.dumps([self.entry]))

    def fingerprint(self, args=()):
        return run.tidy_units(str(self.bdir), [self.src], args)[0][1]

    def test_command_and_cross_arguments_invalidate_a_built_unit(self):
        before = self.fingerprint()
        self.assertEqual(before, self.fingerprint())
        self.entry['command'] += ' -DPROFILE=1'
        self.write_db()
        self.assertNotEqual(before, self.fingerprint())
        self.assertNotEqual(self.fingerprint(), self.fingerprint(['--extra-arg=-mthumb']))

    def test_missing_command_fails_instead_of_using_fallback_flags(self):
        (self.bdir / 'compile_commands.json').write_text('[]')
        with self.assertRaisesRegex(ValueError, 'no compile command'):
            self.fingerprint()

    def fallback_fingerprint(self):
        run._stat_cache.clear()
        run._dir_fp_cache.clear()
        return self.fingerprint()

    def test_an_unbuilt_unit_is_fingerprinted_by_its_include_directories(self):
        inc = self.root / 'include'
        inc.mkdir()
        header = inc / 'example.hpp'
        header.write_text('int example_header;')
        self.entry['command'] = 'c++ -I%s -c' % inc
        self.write_db()
        run.subprocess.run.return_value.stdout = ''  # the object was never built
        with patch.object(run, 'tracked_files_under', side_effect=lambda d: [
                str(p) for p in Path(d).rglob('*') if p.is_file()]):
            before = self.fallback_fingerprint()
            self.assertEqual(before, self.fallback_fingerprint())  # a run settles it
            header.write_text('int changed_include_header;')
            self.assertNotEqual(before, self.fallback_fingerprint())
            sibling = self.root / 'libraries' / 'example.hpp'
            sibling.write_text('int sibling;')
            before = self.fallback_fingerprint()
            sibling.write_text('int changed_sibling_header;')
            self.assertNotEqual(before, self.fallback_fingerprint())

    def two_variants(self):
        first = dict(self.entry, output='first.o', command='c++ -DFIRST')
        self.header = self.root / 'first.hpp'
        self.header.write_text('int first_header;')
        run.subprocess.run.return_value.stdout = (
            '../../first.o: #deps 1\n    %s\n'
            '../../a.o: #deps 1\n    ../../libraries/example.cpp\n' % self.header)
        self.entries = [first, self.entry]
        self.write_variants()
        return first

    def write_variants(self):
        (self.bdir / 'compile_commands.json').write_text(json.dumps(self.entries))

    def test_first_compile_command_changes_invalidate_while_last_stays_unchanged(self):
        first = self.two_variants()
        before = self.fingerprint()
        self.assertEqual(before, self.fingerprint())
        first['command'] += ' -DCHANGED'
        self.write_variants()
        self.assertNotEqual(before, self.fingerprint())

    def test_first_object_header_changes_invalidate_while_last_stays_unchanged(self):
        self.two_variants()
        before = self.fingerprint()
        self.header.write_text('int changed_first_header;')
        run._stat_cache.clear()
        self.assertNotEqual(before, self.fingerprint())

    def test_an_unbuilt_units_include_directories_cover_every_variant(self):
        first = self.two_variants()
        inc = self.root / 'first_include'
        inc.mkdir()
        header = inc / 'first.hpp'
        header.write_text('int first_header;')
        first['command'] = 'c++ -DFIRST -isystem %s' % inc
        self.write_variants()
        run.subprocess.run.return_value.stdout = ''  # neither object was built
        with patch.object(run, 'tracked_files_under', side_effect=lambda d: [
                str(p) for p in Path(d).rglob('*') if p.is_file()]):
            before = self.fallback_fingerprint()
            self.assertEqual(before, self.fallback_fingerprint())
            header.write_text('int changed_first_include_header;')
            self.assertNotEqual(before, self.fallback_fingerprint())

    def test_outer_routes_every_source_with_component_lint_mapping(self):
        import sys
        sys.path.insert(0, str(TOOLS))
        import check
        profiles = check.TIDY_CROSS | check.TIDY_MACHINE
        files = [pre + 'example.cpp' if pre.endswith('/') else pre
                 for pre in profiles] + [self.src]
        seen = {}
        def units(bdir, sources, args):
            seen.update((f, Path(bdir).name) for f in sources)
            return []
        with patch.object(run, 'sources', return_value=files), \
                patch.object(run.os.path, 'exists', return_value=True), \
                patch.object(run, 'cross_tidy_args', return_value=[]), \
                patch.object(run, 'tidy_units', side_effect=units), \
                patch.object(check, 'absent_here', return_value=False), \
                patch.object(run, 'Ledger'):
            run.stage_tidy(None, True)
        self.assertEqual(set(seen), set(files))
        for f, preset in seen.items():
            expected = next((p for pre, p in profiles.items() if f.startswith(pre)),
                            'linux-clang')
            self.assertEqual(preset, expected)

    def test_a_profile_whose_headers_are_elsewhere_is_named_and_not_run(self):
        import check
        source = 'hal/windows/example/src/example.cpp'
        with patch.object(run, 'sources', return_value=[source]), \
                patch.object(check, 'absent_here', side_effect='windows-clang'.__eq__), \
                patch.object(run, 'Ledger'):
            result = run.stage_tidy(None, False)
        self.assertEqual(result.state, 'clean')
        self.assertIn('1 windows-clang sources unchecked (no headers here)', result.note)

    def test_headers_are_looked_for_only_for_a_machine_profile(self):
        import tidy_profiles
        with patch.object(tidy_profiles.glob, 'glob', return_value=[]), \
                patch.dict(tidy_profiles.os.environ, {'VTR_WINDOWS_VC_ROOT': ''}):
            self.assertTrue(tidy_profiles.absent_here('windows-clang'))
            self.assertFalse(tidy_profiles.absent_here('linux-clang'))
            tidy_profiles.os.environ['VTR_WINDOWS_VC_ROOT'] = '/somewhere'
            self.assertFalse(tidy_profiles.absent_here('windows-clang'))

    def test_native_sources_select_their_actual_compiled_profiles(self):
        from tidy_profiles import TIDY_CROSS
        expected = {
            'hal/x86_64/src/machine.cpp': 'kvm-x86_64',
            'hal/rp2350/tests/target_probe.cpp': 'qemu-cortex-m',
            'libraries/core/unwind/src/abi.cpp': 'kvm-x86_64',
            'libraries/core/unwind/src/image_tables.cpp': 'kvm-x86_64',
            'libraries/core/cxxabi/src/class_walk.cpp': 'kvm-x86_64',
            'libraries/core/cxxabi/src/end_cleanup.cpp': 'qemu-cortex-m',
            'libraries/core/unwind/src/ehabi_abi.cpp': 'qemu-cortex-m'}
        for source, preset in expected.items():
            self.assertEqual(next((p for pre, p in TIDY_CROSS.items()
                                   if source.startswith(pre)), 'linux-clang'), preset)

    def test_absent_required_profile_fails(self):
        with patch.object(run, 'sources', return_value=[self.src]), \
                patch.object(run.os.path, 'exists', return_value=False), \
                patch.object(run, 'Ledger'):
            self.assertEqual(run.stage_tidy(None, False).state, 'FAIL')

    def test_metadata_regeneration_failure_and_deadline_stop_analysis(self):
        for rc, late, state in [(1, False, 'FAIL'), (0, True, 'left')]:
            with self.subTest(state=state), \
                    patch.object(run, 'sources', return_value=[self.src]), \
                    patch.object(run, 'Ledger'), \
                    patch.object(run, 'fresh_log', return_value='fixture.log'), \
                    patch.object(run, 'excerpt', return_value=[]), \
                    patch.object(run, 'run_cmd', return_value=(rc, late)) as command, \
                    patch.object(run, 'tidy_units') as units:
                self.assertEqual(run.stage_tidy(Mock(), False).state, state)
                self.assertEqual(command.call_args.args[0][-2:], ['--target', 'build.ninja'])
                units.assert_not_called()


class CompilerContracts(unittest.TestCase):
    write_db = TidyMetadata.write_db

    def setUp(self):
        TidyMetadata.setUp(self)
        from ci import tidy_contracts
        self.contracts = tidy_contracts
        (self.bdir / 'compile_commands.json').write_text('[]')
        self.test = dict(name='compile_zero', command=['c++', str(self.root / self.src)],
                         properties=[dict(name='LABELS', value=[
                             'compiler-contract:' + str(self.root / self.src)])])
        self.ledger = Mock()
        self.ledger.done.return_value = True
        self.ledger.data = {'compile_zero': {'outcome': 'passed'}}
        self.dep = self.root / 'dependency'
        self.dep.mkdir()
        (self.dep / 'header.hpp').write_text('int dependency;')
        (self.bdir / 'vtr-manifest.json').write_text(json.dumps([
            dict(name='example', dir=str(self.root / 'libraries'), deps=['dependency']),
            dict(name='dependency', dir=str(self.dep), deps=[])]))

    def classify(self):
        run.subprocess.run.return_value.stdout = json.dumps({'tests': [self.test]})
        return self.contracts.ast_sources(str(self.bdir), [self.src],
                                          lambda *_: [('compile_zero', 'current')], self.ledger)

    def test_explicit_contract_is_stable_and_uses_current_test_fingerprint(self):
        self.assertEqual(self.classify(), ([], 1))
        self.assertEqual(self.classify(), ([], 1))
        self.ledger.done.assert_called_with('compile_zero', 'current')

    def test_unlabelled_and_mislabelled_sources_fail(self):
        for labels in ([], ['compiler-contract:/unrelated.cpp']):
            self.test['properties'][0]['value'] = labels
            with self.assertRaisesRegex(ValueError, 'mismatched compiler contract'):
                self.classify()

    def test_label_without_exact_command_source_fails(self):
        self.test['command'] = ['c++', '/unrelated.cpp']
        with self.assertRaisesRegex(ValueError, 'no compile command or compiler contract'):
            self.classify()

    def test_stale_contract_fails(self):
        self.ledger.done.return_value = False
        with self.assertRaisesRegex(ValueError, 'not current'):
            self.classify()

    def test_root_and_unknown_definers_remain_errors(self):
        for directory in (self.root, self.root / 'unknown'):
            with self.assertRaisesRegex(ValueError, 'no component manifest owner'):
                self.contracts.dependency_fingerprint(
                    self.test, str(self.bdir), str(directory), lambda _: 'fp', run.stat_of)

    def test_root_registration_crashes_metadata_until_component_owns_it(self):
        self.test['backtrace'] = 0
        metadata = dict(tests=[self.test], backtraceGraph=dict(
            nodes=[dict(file=0)], files=[str(self.root / 'CMakeLists.txt')]))
        run.subprocess.run.return_value.stdout = json.dumps(metadata)
        with self.assertRaisesRegex(ValueError, 'no component manifest owner'):
            run.test_units('linux-clang', [])
        metadata['backtraceGraph']['files'] = [str(self.root / 'libraries/CMakeLists.txt')]
        run.subprocess.run.return_value.stdout = json.dumps(metadata)
        with patch.object(run, 'tools_python_fp', return_value='tools'), \
                patch.object(run, 'dir_fingerprint', return_value='headers'):
            units = run.test_units('linux-clang', [])
            self.assertEqual([name for name, _ in units], ['compile_zero'])
            self.assertEqual(units, run.test_units('linux-clang', []))

    def test_skipped_contract_is_not_compiler_coverage(self):
        self.ledger.data['compile_zero']['outcome'] = 'skipped'
        with self.assertRaisesRegex(ValueError, 'not current'):
            self.classify()

    def test_every_owning_variant_requires_a_current_pass(self):
        other = dict(self.test, name='compile_one')
        run.subprocess.run.return_value.stdout = json.dumps({'tests': [self.test, other]})
        with self.assertRaisesRegex(ValueError, 'compile_one'):
            self.contracts.ast_sources(str(self.bdir), [self.src],
                                       lambda *_: [('compile_zero', 'current')], self.ledger)

    def test_unreadable_ctest_metadata_fails(self):
        run.subprocess.run.return_value.returncode = 1
        with self.assertRaisesRegex(ValueError, 'cannot read'):
            self.classify()

    def test_changed_source_invalidates_the_reused_contract_test(self):
        self.test['backtrace'] = 0
        run.subprocess.run.return_value.stdout = json.dumps({'tests': [self.test],
            'backtraceGraph': dict(nodes=[dict(file=0)],
                                  files=[str(self.root / 'libraries/CMakeLists.txt')])})
        with patch.object(run, 'tools_python_fp', return_value='tools'), \
                patch.object(run, 'tracked_files_under',
                             side_effect=lambda d: [str(p) for p in Path(d).rglob('*')
                                                    if p.is_file()]):
            before = run.test_units('linux-clang', [])
            (self.root / self.src).write_text('int changed_source;')
            run._stat_cache.clear()
            run._dir_fp_cache.clear()
            self.assertNotEqual(before, run.test_units('linux-clang', []))
            before = run.test_units('linux-clang', [])
            (self.dep / 'header.hpp').write_text('int changed_dependency_header;')
            run._stat_cache.clear()
            run._dir_fp_cache.clear()
            self.assertNotEqual(before, run.test_units('linux-clang', []))

    def test_response_file_change_invalidates_a_contract_without_command_change(self):
        response = self.bdir / 'flags.rsp'
        response.write_text('-DPROFILE=1')
        self.test['command'].append('@flags.rsp')
        fingerprints = lambda d: 'unchanged'
        before = self.contracts.dependency_fingerprint(
            self.test, str(self.bdir), str(self.root / 'libraries'), fingerprints, run.stat_of)
        response.write_text('-DPROFILE=123')
        run._stat_cache.clear()
        after = self.contracts.dependency_fingerprint(
            self.test, str(self.bdir), str(self.root / 'libraries'), fingerprints, run.stat_of)
        self.assertNotEqual(before, after)

    def test_relative_response_file_uses_ctest_working_directory(self):
        working_dir = self.root / 'contract-work'
        working_dir.mkdir()
        response = working_dir / 'flags.rsp'
        response.write_text('-DPROFILE=1')
        self.test['command'].append('@flags.rsp')
        self.test['properties'].append(dict(name='WORKING_DIRECTORY', value=str(working_dir)))
        fingerprints = lambda d: 'unchanged'
        before = self.contracts.dependency_fingerprint(
            self.test, str(self.bdir), str(self.root / 'libraries'), fingerprints, run.stat_of)
        response.write_text('-DPROFILE=123')
        run._stat_cache.clear()
        after = self.contracts.dependency_fingerprint(
            self.test, str(self.bdir), str(self.root / 'libraries'), fingerprints, run.stat_of)
        self.assertNotEqual(before, after)

    def test_a_tools_change_invalidates_only_tests_that_run_python(self):
        script = self.root / 'tools/usage/run.py'
        script.parent.mkdir(parents=True)
        script.write_text('print(1)\n')
        helper = self.root / 'tools/netns/helper.py'
        helper.parent.mkdir(parents=True)
        helper.write_text('x = 1\n')
        binary = self.bdir / 'vtr/example_test'
        binary.parent.mkdir(parents=True)
        binary.write_text('')
        run.subprocess.run.return_value.stdout = json.dumps(dict(tests=[
            dict(name='binary_test', command=[str(binary)], properties=[]),
            dict(name='script_test', command=['/usr/bin/python3', str(script)],
                 properties=[])]))
        def units():
            run._py_fp = None
            run._stat_cache.clear()
            return dict(run.test_units('linux-clang', []))
        before = units()
        helper.write_text('x = 12345\n')
        after = units()
        self.assertEqual(before['binary_test'], after['binary_test'])
        self.assertNotEqual(before['script_test'], after['script_test'])

    def test_a_written_output_is_not_an_input_to_the_fingerprint(self):
        output = self.bdir / 'vtr/example.o'
        output.parent.mkdir(parents=True, exist_ok=True)
        source = self.root / 'libraries/example.cpp'
        run.subprocess.run.return_value.stdout = json.dumps(dict(tests=[
            dict(name='compile_test', command=['/usr/bin/clang++-20', '-c', '-o', str(output),
                                               str(source)], properties=[])]))
        def units():
            run._stat_cache.clear()
            return dict(run.test_units('linux-clang', []))['compile_test']
        before = units()
        output.write_text('object')
        self.assertEqual(before, units())
        source.write_text('int changed;')
        self.assertNotEqual(before, units())


class ToolchainDefinitions(unittest.TestCase):
    def test_mcu_definitions_survive_stale_flags_without_discarding_custom_flags(self):
        for name in ('cortex-m33', 'riscv32'):
            with self.subTest(name=name), tempfile.TemporaryDirectory() as tmp:
                root = Path(tmp)
                (root / 'bin').mkdir()
                for compiler in ('arm-none-eabi-gcc', 'riscv-none-elf-gcc'):
                    fake = root / 'bin' / compiler
                    fake.write_text('#!/bin/sh\necho /fixture/libgcc.a\n')
                    fake.chmod(0o755)
                toolchain = root / 'toolchain.cmake'
                toolchain.write_text((TOOLS.parent / 'cmake/toolchains' /
                                      (name + '-freestanding.cmake')).read_text())
                (root / 'CMakeLists.txt').write_text(
                    'cmake_minimum_required(VERSION 3.28)\nproject(fixture NONE)\n'
                    'get_directory_property(defs COMPILE_DEFINITIONS)\n'
                    'file(WRITE "${CMAKE_BINARY_DIR}/defs" "${defs}")\n')
                command = ['cmake', '-S', str(root), '-B', str(root / 'build'),
                           '-DCMAKE_TOOLCHAIN_FILE=' + str(toolchain),
                           '-DVTR_ARM_NONE_EABI=' + str(root),
                           '-DVTR_RISCV_NONE_ELF=' + str(root),
                           '-DCMAKE_CXX_FLAGS:STRING=-DCUSTOM_FLAG=1']
                for _ in range(2):
                    result = subprocess.run(command, capture_output=True, text=True, timeout=20)
                    self.assertEqual(result.returncode, 0, result.stderr)
                    defs = (root / 'build/defs').read_text().split(';')
                    self.assertIn('VTR_ALLOC_PAGE_CHUNK_BYTES=0', defs)
                    self.assertIn('VTR_ALLOC_CPU_CHUNK_BYTES=16384', defs)
                    self.assertIn('CMAKE_CXX_FLAGS:STRING=-DCUSTOM_FLAG=1',
                                  (root / 'build/CMakeCache.txt').read_text())
