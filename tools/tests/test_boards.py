"""tools/boards.py on a fixture tree in a git repository: a board with an image, its tests on
two presets, a plan and recorded runs. Each level, each refusal of a manifest that claims what
the tree does not show, the pages, and `record`."""
import contextlib
import importlib.util
import io
import json
from pathlib import Path
import subprocess
import tempfile
import unittest

_TOOL = Path(__file__).resolve().parents[1] / 'boards.py'
_spec = importlib.util.spec_from_file_location('vtr_boards_tool', _TOOL)
boards = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(boards)

CMAKE = '''
function(component name kind dir)
  set(where "${CMAKE_SOURCE_DIR}/${dir}")
  set_property(GLOBAL APPEND PROPERTY VTR_MANIFEST_ENTRIES
    "{\\"name\\": \\"${name}\\", \\"kind\\": \\"${kind}\\", \\"dir\\": \\"${where}\\"}")
endfunction()
component(timer-x driver hal/timer-x)
component(uart driver hal/uart)
component(core portable libraries/core)
component(web portable libraries/web)
component(web-json portable libraries/web-json)
target_link_libraries(vtr_web PUBLIC vtr_core)
target_link_libraries(vtr_timer_x INTERFACE vtr_core)
if(BOARD)
  add_executable(app app.cpp)
  target_link_libraries(app PRIVATE vtr_web vtr_timer_x vtr_warnings)
  add_executable(timer_board timer.cpp)
  target_link_libraries(timer_board PRIVATE vtr_timer_x)
  add_test(NAME timer_qemu COMMAND python3 /x/qemu_run.py --machine pi --dtb t)
  add_test(NAME web_qemu COMMAND python3 /x/web.py --board pi --dtb t)
  add_test(NAME app_qemu COMMAND python3 /x/web.py $<TARGET_FILE_DIR:app>/app.img --machine pi)
  add_test(NAME other_qemu COMMAND python3 /x/qemu_run.py --machine virt --name pi)
else()
  add_subdirectory(libraries/core)
  add_subdirectory(libraries/web-json)
  add_executable(small_test small.cpp)
  target_link_libraries(small_test PRIVATE vtr_timer_x)
  add_test(NAME small_test COMMAND small_test)
  add_test(NAME uart_test COMMAND uart_test)
  add_test(NAME timer_test COMMAND timer_test)
  add_test(NAME off_test COMMAND off_test)
  set_tests_properties(off_test PROPERTIES DISABLED TRUE)
endif()
'''
PLAN = '''# Phase 15x: the board

- [ ] The timer on the board: on a real one.
- [x] The console wired. Done.
- [ ] Twice the same.
- [ ] Twice the other.
'''


def manifest():
    return {
        'name': 'Pi', 'about': 'A board.', 'phase': '15x', 'preset': 'p',
        'emulator': {'name': 'QEMU', 'words': [['--machine', 'pi'], ['web.py', '--board', 'pi']]},
        'images': ['app'],
        'hardware': [
            {'function': 'Timer', 'component': ['timer-x'], 'plan': ['15x: The timer']},
            {'function': 'Console', 'component': ['uart'], 'plan': ['15x: The console']},
            {'function': 'Radio'},
            {'function': 'Clock chip', 'not_needed': 'it has none'}],
        'exercises': {'timer_qemu': ['Timer'], 'timer_test': ['Timer'], 'uart_test': ['Console'],
                      'web_qemu': ['web']},
        'board_mark': {'expect': 'counter 19 MHz', 'why': 'QEMU counts at 62',
                       'ok': r'(?m)^ended: well\n\Z'},
        'hardware_tests': {'timer_board': {'about': 'the timer', 'expect': ['timer: [0-9]+ ok']}}}


class Fixture(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name).resolve()
        self.put('CMakePresets.json', json.dumps({'configurePresets': [
            {'name': 'p', 'cacheVariables': {'BOARD': 'ON'}}, {'name': 'linux-gcc'}]}))
        self.put('CMakeLists.txt', CMAKE)
        self.put('libraries/core/CMakeLists.txt', 'add_test(NAME core_test COMMAND core_test)\n')
        self.put('libraries/web-json/CMakeLists.txt', 'add_test(NAME wj_test COMMAND wj_test)\n')
        self.put('hal/timer-x/timer.hpp', 'int a;\n')
        self.put('hal/uart/uart.hpp', 'int b;\n')
        self.put('plan/phase-15x-pi.md', PLAN)
        self.put('platforms/support/README.md', '')
        self.m = manifest()
        self.save()
        self.git('init', '-q')
        self.commit()

    def put(self, rel, text):
        path = self.root / rel
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text)

    def save(self):
        self.put('platforms/support/pi.json', json.dumps(self.m))

    def git(self, *args):
        return subprocess.run(['git', '-c', 'user.name=t', '-c', 'user.email=t@t', *args],
                              cwd=self.root, check=True, capture_output=True, text=True).stdout

    def commit(self):
        self.git('add', '-A')
        self.git('commit', '-q', '-m', 'x')
        return self.git('rev-parse', 'HEAD').strip()

    def runs(self, *runs, log='counter 19 MHz\ntimer: 5 ok, quick\nended: well\n',
             test='timer_board'):
        """These runs, after those there are."""
        path = self.root / boards.RUNS
        all_runs = json.loads(path.read_text())['runs'] if path.exists() else []
        for rev, date, result in runs:
            run = {'board': 'pi', 'test': test, 'rev': rev, 'date': date, 'result': result,
                   'status': 0, 'why': ['no reason'], 'log_sha256': boards.digest(log.encode())}
            all_runs.append(run)
            self.put(boards.log_name(run), log)
        self.put(boards.RUNS, json.dumps({'runs': all_runs}))

    def tool(self, *argv):
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            status = boards.main(list(argv), self.root)
        return status, out.getvalue()

    def board(self):
        self.save()
        return boards.Board(boards.Tree(self.root), 'pi')

    def row(self, label):
        b = self.board()
        self.assertEqual(b.errors, [])
        return next(r for r in b.hardware + b.software if r.label == label)

    def error(self, text):
        self.assertIn(text, '\n'.join(self.board().errors))


class Levels(Fixture):
    def test_a_test_in_the_boards_emulator_is_emulated_and_outranks_a_model(self):
        r = self.row('Timer')
        self.assertEqual((r.level, r.evidence), ('emulated', '`timer_qemu`'))

    def test_a_host_test_is_modeled(self):
        r = self.row('Console')
        self.assertEqual((r.level, r.evidence), ('modeled', '`uart_test`'))

    def test_the_boards_code_without_a_test_is_unfinished_and_no_code_unstarted(self):
        del self.m['exercises']['uart_test']
        self.m['hardware'][1].update(here='It is wired', note='Slow')
        r = self.row('Console')
        self.assertEqual((r.level, r.evidence),
                         ('unfinished', 'no test shows it. It is wired. Slow'))
        self.assertEqual(self.row('Radio').level, 'unstarted')

    def test_a_driver_that_the_board_does_not_use_is_unstarted(self):
        del self.m['exercises']['uart_test']
        self.m['hardware'][1] = {'function': 'Console', 'driver': ['uart']}
        r = self.row('Console')
        self.assertEqual((r.level, r.evidence, r.components), (
            'unstarted', 'the driver exists: [`uart`](../../hal/uart/README.md)', []))

    def test_not_needed_shows_its_reason(self):
        r = self.row('Clock chip')
        self.assertEqual((r.level, r.evidence), ('not needed', 'it has none'))

    def test_libraries_come_from_the_link_graph(self):
        self.assertEqual([r.label for r in self.board().software], ['core', 'web'])

    def test_a_linked_library_is_emulated_only_when_a_test_exercises_it(self):
        self.assertEqual(self.row('web').level, 'emulated')
        r = self.row('core')
        self.assertEqual((r.level, r.evidence), ('host-tested', 'its own tests'))

    def test_a_library_that_a_model_test_exercises_is_modeled(self):
        self.m['exercises']['timer_test'] = ['Timer', 'core']
        r = self.row('core')
        self.assertEqual((r.level, r.evidence), ('modeled', '`timer_test`'))

    def test_a_library_may_have_a_note(self):
        self.m['library_notes'] = {'core': 'Seen in its gauges'}
        self.assertEqual(self.row('core').evidence, 'its own tests. Seen in its gauges')
        self.m['library_notes']['uart'] = 'x'
        self.error("a note on 'uart', which is no library of the page")

    def test_a_library_without_tests_is_unfinished(self):
        # web-json's tests, in a directory whose name starts with web's, are not web's.
        del self.m['exercises']['web_qemu']
        self.assertEqual(self.row('web').level, 'unfinished')

    def test_only_an_open_plan_item_is_left_to_do(self):
        self.assertEqual(self.row('Timer').left,
                         '[15x](../../plan/phase-15x-pi.md): The timer')
        self.assertEqual(self.row('Console').left, '')

    def test_a_done_phases_file_is_found(self):
        self.put('plan/done/phase-3-old.md', '- [ ] Left over.\n')
        self.m['hardware'][2]['plan'] = ['3: Left']
        self.assertIn('plan/done/phase-3-old.md', self.row('Radio').left)


class Runs(Fixture):
    def setUp(self):
        super().setUp()
        self.m['exercises']['timer_board'] = ['Timer']
        self.save()
        self.rev = self.commit()

    def test_without_a_run_the_board_test_shows_nothing(self):
        self.assertEqual(self.row('Timer').level, 'emulated')

    def test_a_passed_run_is_tested(self):
        self.runs((self.rev, '2026-12-23', 'passed'))
        r = self.row('Timer')
        self.assertEqual((r.level, r.evidence), ('tested', '`timer_board`, 2026-12-23'))

    def test_a_change_of_the_component_since_is_said(self):
        self.runs((self.rev, '2026-12-23', 'passed'))
        self.put('hal/uart/uart.hpp', 'int c;\n')
        self.assertEqual(self.row('Timer').level, 'tested')
        self.put('hal/timer-x/timer.hpp', 'int c;\n')
        self.assertEqual(self.row('Timer').level, 'tested at %s, changed since' % self.rev[:9])
        self.assertEqual(self.board().counts(self.board().hardware), [1, 0, 1, 0, 0, 1, 1])

    def test_only_a_change_that_an_image_can_hold_is_said(self):
        self.runs((self.rev, '2026-12-23', 'passed'))
        d = 'hal/timer-x/'
        held = ('CMakeLists.txt', 'include/vtr/timer/tests.hpp', 'include/vtr/timer/tests/a.hpp',
                'src/timer.cpp', 'link.ld', 'font/a.bin', 'demo/main.cpp')
        others = ('USAGE.md', 'README.md', 'docs/more.md', 'tests/timer_test.cpp',
                  'examples/first.cpp', 'benchmarks/timer_bench.cpp', 'fuzz/timer_fuzz.cpp')
        for name in held + others:
            self.put(d + name, 'old\n')
        self.rev = self.commit()
        self.runs((self.rev, '2026-12-24', 'passed'))
        for name in others:
            self.put(d + name, 'new\n')
        self.put('hal/timer-x/examples/second.cpp', 'added\n')
        self.commit()
        self.assertEqual(self.row('Timer').level, 'tested')
        for name in held:
            with self.subTest(name):
                self.put(d + name, 'new\n')
                self.assertEqual(self.row('Timer').level,
                                 'tested at %s, changed since' % self.rev[:9])
                self.put(d + name, 'old\n')

    def test_a_cmake_file_that_declares_another_example_still_says_tested(self):
        name = 'hal/timer-x/CMakeLists.txt'
        text = ('vtr_library(NAME timer-x)\n'
                'vtr_test(NAME a SOURCES a.cpp)\n')
        self.put(name, text)
        self.rev = self.commit()
        self.runs((self.rev, '2026-12-24', 'passed'))
        old = 'tested at %s, changed since' % self.rev[:9]
        for new, level in (
                (text + 'vtr_example(NAME b\n  SOURCES b.cpp)\n', 'tested'),
                (text.replace('a.cpp', 'c.cpp'), 'tested'),
                (text + 'vtr_benchmark(NAME b)\nvtr_fuzz(NAME f)\n', 'tested'),
                (text + 'vtr_example(NAME b)\nadd_compile_options(-O3)\n', old),
                (text.replace('timer-x', 'timer-x DEPS core'), old),
                (text + 'vtr_example(NAME $<IF:(x)>)\n', old)):
            with self.subTest(new):
                self.put(name, new)
                self.assertEqual(self.row('Timer').level, level)
        (self.root / name).unlink()
        self.assertEqual(self.row('Timer').level, old)

    def test_a_cmake_file_that_the_run_did_not_have_counts(self):
        self.runs((self.rev, '2026-12-23', 'passed'))
        self.put('hal/timer-x/CMakeLists.txt', 'vtr_test(NAME a)\n')
        self.git('add', '-A')
        self.assertEqual(self.row('Timer').level, 'tested at %s, changed since' % self.rev[:9])

    def test_a_changed_file_that_is_no_text_counts(self):
        path = self.root / 'hal/timer-x/font.bin'
        path.write_bytes(b'\xff\xfe')
        self.rev = self.commit()
        self.runs((self.rev, '2026-12-23', 'passed'))
        self.assertEqual(self.row('Timer').level, 'tested')
        path.write_bytes(b'\xff\xfd')
        self.assertEqual(self.row('Timer').level, 'tested at %s, changed since' % self.rev[:9])

    def test_the_last_run_counts_and_a_failure_shows(self):
        self.runs((self.rev, '2026-12-22', 'passed'), (self.rev, '2026-12-23', 'failed'))
        r = self.row('Timer')
        self.assertEqual(r.level, 'emulated')
        self.assertTrue(r.evidence.startswith('failed on the board (`timer_board`, 2026-12-23'))
        self.runs((self.rev, '2026-12-23', 'passed'))
        self.assertEqual(self.row('Timer').level, 'tested')

    def test_of_one_days_runs_the_last_recorded_says_what_changed_since(self):
        # Two tests of one row at two revisions, in both orders: whatever their names are,
        # only a run at the newer revision has seen the change.
        self.m['hardware_tests']['app'] = {'about': 'all of it', 'expect': ['timer']}
        self.m['exercises']['app'] = ['Timer']
        self.put('hal/timer-x/timer.hpp', 'int c;\n')
        self.save()
        newer = self.commit()
        for first, second, level in ((self.rev, newer, 'tested'), (
                newer, self.rev, 'tested at %s, changed since' % self.rev[:9])):
            (self.root / boards.RUNS).unlink(missing_ok=True)
            self.runs((first, '2026-12-23', 'passed'))
            self.runs((second, '2026-12-23', 'passed'), test='app')
            self.assertEqual(self.row('Timer').level, level)

    def test_a_run_whose_exit_status_was_not_noted_says_so(self):
        page = self.root / 'platforms/support/pi.md'
        path = self.root / boards.RUNS
        self.runs((self.rev, '2026-12-21', 'failed'), log='counter 19 MHz\n')
        self.runs((self.rev, '2026-12-23', 'passed'))
        self.tool('write')
        self.assertNotIn('was not noted', page.read_text())
        noted = json.loads(path.read_text())['runs']
        for without, who in (((0, 1), 'any of these runs'),
                             ((0,), '`timer_board` of 2026-12-21 at ' + self.rev[:9])):
            path.write_text(json.dumps({'runs': [
                {k: v for k, v in r.items() if k != 'status' or i not in without}
                for i, r in enumerate(noted)]}))
            self.assertEqual(self.tool('write')[0], 0)
            self.assertIn('The exit status of the program that ran the test was not noted for %s; '
                          'the log alone says how it ended.\n' % who, page.read_text())
            self.assertNotIn('exited with', page.read_text())

    def test_a_failed_run_stays_on_the_page_after_a_passed_one(self):
        self.runs((self.rev, '2026-12-21', 'failed'),
                  log='counter 19 MHz\n  [FAIL] at `noon`: late\nended: well\n')
        self.runs((self.rev, '2026-12-22', 'failed'), log='counter 19 MHz\n')
        self.runs((self.rev, '2026-12-23', 'passed'))
        self.assertEqual(self.tool('write')[0], 0)
        text = (self.root / 'platforms/support/pi.md').read_text()
        self.assertIn('1 of its 1 tests, last on 2026-12-23; 1 passed. 2 earlier runs failed.\n',
                      text)
        failed = [boards.log_name(r)[len(boards.DIR) + 1:]
                  for r in boards.Tree(self.root).runs[:2]]
        self.assertIn('An earlier run failed, 2026-12-21 at %s ([log](%s)); '
                      "`[FAIL] at 'noon': late`.\n" % (self.rev[:9], failed[0]), text)
        self.assertIn('2026-12-22 at %s ([log](%s)); `no reason`.\n' % (
            self.rev[:9], failed[1]), text)
        self.assertEqual(self.tool('check')[0], 0)
        (self.root / boards.DIR / failed[0]).unlink()
        self.assertIn('is not the log that was recorded', self.tool('check')[1])

    def test_a_kept_log_that_says_fail_or_not_that_it_ended_well_is_no_evidence(self):
        for log in ('counter 19 MHz\ntimer: 5 ok\n[FAIL] late\nended: well\n',
                    'counter 19 MHz\ntimer: 5 ok\n',
                    'counter 19 MHz\ntimer: 5 ok\nended: well\nnot said: x\n'):
            self.runs((self.rev, '2026-12-23', 'passed'), log=log)
            self.assertEqual(self.row('Timer').level, 'emulated', log)

    def test_another_boards_run_is_not_this_ones(self):
        self.runs((self.rev, '2026-12-23', 'passed'))
        path = self.root / boards.RUNS
        path.write_text(path.read_text().replace('"pi"', '"zero"'))
        logs = self.root / boards.LOGS
        (logs / 'pi-timer_board.txt').rename(logs / 'zero-timer_board.txt')
        self.assertEqual(self.row('Timer').level, 'emulated')
        status, out = self.tool('write')
        self.assertEqual(status, 1)
        self.assertIn("a run on 'zero', which has no manifest", out)

    def test_a_run_that_lacks_what_the_test_now_expects_is_no_evidence(self):
        self.runs((self.rev, '2026-12-23', 'passed'))
        self.m['hardware_tests']['timer_board']['expect'].append('timer: early shot')
        r = self.row('Timer')
        self.assertEqual((r.level, r.evidence), (
            'emulated', 'the run on the board lacks what `timer_board` now expects; '
                        '`timer_qemu`'))
        self.save()
        self.tool('write')
        self.assertIn('```text\ncounter 19 MHz\ntimer: 5 ok, quick\n'
                      'NOT IN THE LOG: timer: early shot\nended: well\n```\n',
                      (self.root / 'platforms/support/pi.md').read_text())

    def test_a_run_whose_log_is_not_from_the_board_is_no_evidence(self):
        self.runs((self.rev, '2026-12-23', 'passed'),
                  log='counter 62 MHz\ntimer: 5 ok\nended: well\n')
        self.assertEqual(self.row('Timer').level, 'emulated')

    def test_a_run_needs_the_boards_mark(self):
        self.runs((self.rev, '2026-12-23', 'passed'))
        del self.m['board_mark']
        self.error('a run is recorded, and no `board_mark` shows where it ran')

    def test_a_kept_log_is_the_one_that_was_recorded(self):
        self.runs((self.rev, '2026-12-23', 'passed'))
        self.tool('write')
        self.assertEqual(self.tool('check')[0], 0)
        path = self.root / boards.LOGS / 'pi-timer_board.txt'
        path.write_text('timer: 6 ok, quick\n')
        wrong = 'runs/pi-timer_board.txt is not the log that was recorded'
        self.assertIn(wrong, self.tool('check')[1])
        path.unlink()
        self.assertIn(wrong, self.tool('check')[1])

    def test_a_log_without_a_run_is_found(self):
        self.put(boards.LOGS + '/pi-other.txt', 'x\n')
        self.assertIn('runs/pi-other.txt is of no run', self.tool('check')[1])

    def test_an_unknown_revision_is_refused(self):
        self.runs(('f' * 40, '2026-12-23', 'passed'))
        status, out = self.tool('check')
        self.assertEqual(status, 1)
        self.assertIn('git does not know the revision', out)


class Refusals(Fixture):
    def test_a_test_on_another_machine_does_not_count(self):
        self.m['exercises']['other_qemu'] = ['Timer']
        self.error('other_qemu is no test of the board')

    def test_a_test_on_a_machine_the_emulator_excludes_does_not_count(self):
        self.m['emulator'] = {'name': 'QEMU', 'words': [['qemu_run.py'], ['web.py']],
                              'not': [['--machine', 'virt']]}
        self.assertEqual(self.board().errors, [])
        self.m['exercises']['other_qemu'] = ['Timer']
        self.error('other_qemu is no test of the board')

    def test_a_program_exercises_nothing_that_it_does_not_link(self):
        self.m['exercises']['small_test'] = ['Timer']
        self.assertEqual(self.board().errors, [])
        self.m['exercises']['small_test'] = ['Timer', 'Console']
        self.error("small_test exercises 'Console', yet its program links none of its components")

    def test_each_component_of_a_row_needs_a_test_that_links_it(self):
        self.m['hardware'].append({'function': 'Both', 'component': ['timer-x', 'uart']})
        self.m['exercises']['small_test'] = ['Both']
        self.error('Both: no test named for it links uart')
        self.assertNotIn('timer-x', '\n'.join(self.board().errors))

    def test_a_test_on_the_board_exercises_nothing_that_its_image_does_not_link(self):
        self.m['exercises']['timer_board'] = ['Timer', 'Console']
        self.error("timer_board exercises 'Console', yet its program links none of its components")

    def test_a_test_on_the_board_is_called_what_its_image_is(self):
        self.m['hardware_tests']['timer'] = self.m['hardware_tests'].pop('timer_board')
        self.error("the preset has no image 'timer' to run on the board")

    def test_a_disabled_test_does_not_count(self):
        self.m['exercises']['off_test'] = ['Timer']
        self.error('off_test is no test of the board')

    def test_unfinished_needs_the_boards_own_code(self):
        del self.m['exercises']['uart_test']
        self.error('Console: no test shows it: say what code this board has for it')

    def test_the_boards_code_or_a_driver_is_for_a_row_without_a_test(self):
        self.m['hardware'][0]['here'] = 'why'
        self.error('Timer has a test: `here` is for a row without one')
        self.m['hardware'][1]['driver'] = ['uart', 'urt']
        self.error('Console has a component or a test, so its driver is one')
        self.error("Console: no component 'urt'")

    def test_an_image_in_a_scripts_words_is_the_program(self):
        self.m['exercises']['app_qemu'] = ['Timer', 'Console']
        self.error("app_qemu exercises 'Console', yet its program links none of its components")

    def test_an_unregistered_test_does_not_count(self):
        self.m['exercises']['gone_qemu'] = ['Timer']
        self.error('gone_qemu is no test of the board')

    def test_a_test_must_name_a_row(self):
        self.m['exercises']['timer_qemu'] = ['Tmer']
        self.error("timer_qemu exercises 'Tmer', which is no row")

    def test_a_linked_driver_needs_a_row(self):
        del self.m['hardware'][0]
        self.error('an image links timer-x, and no hardware row names it')

    def test_an_unknown_component_image_or_key(self):
        self.m['hardware'][1]['component'] = ['urt']
        self.m['hardware'][2]['level'] = 'tested'
        self.m['images'] = ['ap']
        self.m['level'] = 'tested'
        self.error("Console: no component 'urt'")
        self.error("Radio: unknown key 'level'")
        self.error("the preset has no image 'ap'")
        self.error("unknown key 'level'")

    def test_a_plan_item_must_exist_once(self):
        self.m['hardware'][2]['plan'] = ['15x: Nowhere', '15x: Twice', '99: The', '15x']
        self.error("0 items of plan/phase-15x-pi.md start with 'Nowhere'")
        self.error("2 items of plan/phase-15x-pi.md start with 'Twice'")
        self.error("no phase file for the plan item '99: The'")
        self.error("no phase file for the plan item '15x'")

    def test_two_rows_of_one_name(self):
        self.m['hardware'].append({'function': 'Radio'})
        self.error("two rows are called 'Radio'")

    def test_not_needed_with_evidence_contradicts_itself(self):
        self.m['hardware'][0]['not_needed'] = 'why'
        self.error('Timer is not needed, yet has a test')


class Pages(Fixture):
    def test_write_then_check_then_stale(self):
        status, out = self.tool('write')
        self.assertEqual((status, out.count('wrote')), (0, 2))
        self.assertEqual(self.tool('write'), (0, ''))
        self.assertEqual(self.tool('check'), (0, 'boards: 2 pages, 0 problems\n'))
        self.put('plan/phase-15x-pi.md', PLAN.replace('- [ ] The timer', '- [x] The timer'))
        status, out = self.tool('check')
        self.assertEqual(status, 1)
        self.assertIn('platforms/support/pi.md is stale', out)

    def test_a_page_without_a_manifest_is_found(self):
        self.tool('write')
        self.put('platforms/support/old.md', '')
        status, out = self.tool('check')
        self.assertEqual(status, 1)
        self.assertIn('old.md: no manifest makes this page', out)

    def test_a_wrong_manifest_writes_nothing(self):
        self.m['images'] = ['ap']
        self.save()
        self.assertEqual(self.tool('write')[0], 1)
        self.assertEqual(self.tool('check')[0], 1)
        self.assertFalse((self.root / 'platforms/support/pi.md').exists())

    def test_what_a_page_says(self):
        self.tool('write')
        text = (self.root / 'platforms/support/pi.md').read_text()
        self.assertIn('**Hardware: 1 emulated, 1 modeled, 1 unstarted, 1 not needed.** '
                      'Libraries: 1 emulated, 1 host-tested.', text)
        self.assertIn('No run on the board itself is recorded in `hardware-runs.json`, so '
                      'nothing here is "tested".', text)
        self.assertIn('What `app` links, by the build files.', text)
        self.assertIn('| Timer | **emulated** | [`timer-x`](../../hal/timer-x/README.md) | '
                      '`timer_qemu` | [15x](../../plan/phase-15x-pi.md): The timer |', text)
        index = (self.root / 'platforms/support/README.md').read_text()
        self.assertIn('| [Pi](pi.md) | 0 | 1 | 1 | 0 | 0 | 1 | 1 |', index)

    def test_a_planned_board_needs_no_preset(self):
        self.m = {'name': 'New', 'about': 'Planned.', 'hardware': [{'function': 'CPU'}]}
        self.save()
        self.assertEqual(self.tool('write')[0], 0)
        self.assertIn('The board has no image yet',
                      (self.root / 'platforms/support/pi.md').read_text())


class Record(Fixture):
    def setUp(self):
        super().setUp()
        self.m['exercises']['timer_board'] = ['Timer']
        self.save()
        self.rev = self.commit()
        self.log = self.root.parent / (self.root.name + '.log')
        self.addCleanup(self.log.unlink, missing_ok=True)
        self.log.write_text('counter 19 MHz\ntimer: 5 ok\nended: well\n')

    def record(self, *more, test='timer_board', board='pi', status=0):
        return self.tool('record', board, test, str(self.log), '--date', '2026-12-23',
                         '--status', str(status), *more)

    def stored(self):
        return json.loads((self.root / boards.RUNS).read_text())['runs']

    def test_a_pass_is_stored_and_the_page_written(self):
        status, _ = self.record()
        self.assertEqual(status, 0)
        r = self.stored()[0]
        self.assertEqual((r['board'], r['test'], r['rev'], r['date'], r['result']),
                         ('pi', 'timer_board', self.rev, '2026-12-23', 'passed'))
        text = (self.root / 'platforms/support/pi.md').read_text()
        self.assertIn('| Timer | **tested** |', text)
        self.assertIn('[Run on the board itself](#runs-on-the-board): 1 of its 1 tests, last on '
                      '2026-12-23; 1 passed.', text)
        self.assertIn('**`timer_board`: passed**, 2026-12-23 at %s '
                      '([log](runs/pi-timer_board.txt)). the timer.\n\n```text\ncounter 19 MHz\n'
                      'timer: 5 ok\nended: well\n```\n' % self.rev[:9], text)
        self.assertNotIn('failed', text)
        self.assertIn('shows that it ran on the board: QEMU counts at 62.', text)
        self.assertEqual(self.tool('check')[0], 0)

    def test_two_expected_things_of_one_line_are_quoted_once(self):
        self.m['hardware_tests']['timer_board']['expect'].append('5 ok')
        self.save()
        self.record('--rev', 'HEAD')
        self.assertIn('```text\ncounter 19 MHz\ntimer: 5 ok\nended: well\n```\n',
                      (self.root / 'platforms/support/pi.md').read_text())

    def test_the_kept_log_names_no_machine_or_network(self):
        self.log.write_bytes(
            b'\x1b[1;32mcounter 19 MHz\x1b[0m\r\n'
            b'address 172.24.1.9 at 5 s, IPv6 fe80::215:5dff:fe0a:765, router fe80::1: up\n'
            b'mac 00:15:5D:0a:07:65 at 12:34:56, vtr::http 1.2, 999.1.1.1\n'
            b'pin 00:15:5D:0a:07:65:66:67:68, GET /home\n'
            b"--- Hyper-V's log\n22:15 18500 'v' started successfully. \n22:16 3086 'v' is slow\n"
            b"\nmore\n22:17 18601 'v' successfully booted an operating system.\n"
            b"22:18 18590 'v' has encountered a fatal error. ErrorCode0: 0x1E, at 172.24.1.9\nx\n"
            b'--- /home/someone/a.b/screen.png (kept)\n--- {"ok": true}\n'
            b'disk D2E32B7B-8DD1-490C-8555-3D2D6A6B3763 of ' +
            boards.socket.gethostname().upper().encode() + b'\ntimer: 5 ok\n')
        self.record()
        self.assertEqual(
            (self.root / boards.log_name(self.stored()[0])).read_text(),
            'counter 19 MHz\naddress <address> at 5 s, IPv6 <address>, router <address>: up\n'
            'mac <mac> at 12:34:56, vtr::http 1.2, 999.1.1.1\n'
            'pin 00:15:5D:0a:07:65:66:67:68, GET /home\n'
            "--- Hyper-V's log\n22:15 18500 'v' started successfully.\n"
            "22:17 18601 'v' successfully booted an operating system.\n"
            "22:18 18590 'v' has encountered a fatal error. ErrorCode0: 0x1E, at <address>\n"
            '--- screen.png (kept)\n--- {"ok": true}\n'
            'disk <id> of <machine>\ntimer: 5 ok\n')

    def test_a_log_without_an_expected_line_is_a_failure(self):
        self.log.write_text('counter 19 MHz\ntimer: none ok\n')
        _, out = self.record()
        self.assertEqual(self.stored()[0]['result'], 'failed')
        self.assertIn('not in the log: timer: [0-9]+ ok', out)

    def test_a_run_that_its_program_calls_failed_is_never_passed(self):
        good = 'counter 19 MHz\ntimer: 5 ok\n'
        for log, status, why in (
                (good + 'ended: badly\n', 0, r'not in the log: (?m)^ended: well\n\Z'),
                (good + 'ended: well\nnot said: x\n', 0, r'not in the log: (?m)^ended'),
                (good + '[FAIL] late\nended: well\n', 0, 'in the log: [FAIL] late'),
                (good + 'ended: well\n', 3, 'the program that ran it exited with 3')):
            self.log.write_text(log)
            _, out = self.record('--rev', 'HEAD', status=status)
            self.assertIn('timer_board on pi: failed', out)
            self.assertIn(why, out)
            run = self.stored()[-1]
            self.assertEqual((run['result'], run['status'], len(run['why'])),
                             ('failed', status, 1))
        text = (self.root / 'platforms/support/pi.md').read_text()
        self.assertIn('The program that ran it exited with 3.\n', text)
        self.assertIn('3 earlier runs failed.', text)
        self.assertEqual(self.tool('check')[0], 0)

    def test_the_exit_status_must_be_given(self):
        with self.assertRaises(SystemExit), contextlib.redirect_stderr(io.StringIO()):
            self.tool('record', 'pi', 'timer_board', str(self.log))
        self.assertFalse((self.root / boards.RUNS).exists())

    def test_a_manifest_that_knows_no_good_end_records_nothing(self):
        del self.m['board_mark']['ok']
        self.save()
        self.assertIn('says that the run ended well (`ok` in', self.record('--rev', 'HEAD')[1])
        self.assertFalse((self.root / boards.RUNS).exists())

    def test_a_picture_is_kept_until_the_next_passed_run(self):
        picture = self.root.parent / (self.root.name + '.png')
        self.addCleanup(picture.unlink, missing_ok=True)
        picture.write_bytes(b'\x89PNG\xff')
        self.record('--picture', str(picture))
        kept = self.root / boards.LOGS / 'pi-timer_board.png'
        page = self.root / 'platforms/support/pi.md'
        self.assertEqual(kept.read_bytes(), b'\x89PNG\xff')
        self.assertIn('![What the board showed](runs/pi-timer_board.png)', page.read_text())
        self.assertEqual(self.tool('check')[0], 0)
        kept.write_bytes(b'other')
        self.assertIn('pi-timer_board.png is not the picture that was recorded',
                      self.tool('check')[1])
        self.assertEqual(self.record('--rev', 'HEAD')[0], 0)
        self.assertFalse(kept.exists())
        self.assertNotIn('What the board showed', page.read_text())
    def test_runs_are_added(self):
        self.record()
        self.record('--rev', 'HEAD')
        self.assertEqual(len(self.stored()), 2)

    def test_a_changed_tree_needs_the_revision(self):
        self.put('hal/timer-x/timer.hpp', 'int d;\n')
        status, out = self.record()
        self.assertEqual(status, 1)
        self.assertIn('uncommitted changes', out)
        self.assertEqual(self.record('--rev', 'HEAD')[0], 0)
        self.assertEqual(self.stored()[0]['rev'], self.rev)

    def test_what_shows_no_run_is_refused(self):
        self.assertIn('no hardware test', self.record(test='timer_qemu')[1])
        self.assertIn('no board', self.record(board='zero')[1])
        self.assertIn('git rev-parse', self.record('--rev', 'nowhere')[1])
        self.log.write_text(' \n')
        self.assertIn('the log is empty', self.record()[1])
        self.assertFalse((self.root / boards.RUNS).exists())

    def test_an_emulators_log_is_refused(self):
        self.log.write_text('counter 62 MHz\ntimer: 5 ok\n')
        self.assertIn("emulator: no line has 'counter 19 MHz' (QEMU counts at 62)",
                      self.record()[1])
        del self.m['board_mark']
        self.save()
        self.assertIn('the manifest knows no such line', self.record()[1])
        self.assertFalse((self.root / boards.RUNS).exists())


if __name__ == '__main__':
    unittest.main()
