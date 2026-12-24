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

    def runs(self, *runs):
        self.put(boards.RUNS, json.dumps({'runs': [
            {'board': 'pi', 'test': 'timer_board', 'rev': rev, 'date': date, 'result': result,
             'log_sha256': '0'} for rev, date, result in runs]}))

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

    def test_code_without_a_test_is_unfinished_and_no_code_unstarted(self):
        del self.m['exercises']['uart_test']
        self.assertEqual(self.row('Console').level, 'unfinished')
        self.assertEqual(self.row('Radio').level, 'unstarted')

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

    def test_the_last_run_counts_and_a_failure_shows(self):
        self.runs((self.rev, '2026-12-22', 'passed'), (self.rev, '2026-12-23', 'failed'))
        r = self.row('Timer')
        self.assertEqual(r.level, 'emulated')
        self.assertTrue(r.evidence.startswith('failed on the board (`timer_board`, 2026-12-23'))
        self.runs((self.rev, '2026-12-22', 'failed'), (self.rev, '2026-12-23', 'passed'))
        self.assertEqual(self.row('Timer').level, 'tested')

    def test_another_boards_run_is_not_this_ones(self):
        self.runs((self.rev, '2026-12-23', 'passed'))
        path = self.root / boards.RUNS
        path.write_text(path.read_text().replace('"pi"', '"zero"'))
        self.assertEqual(self.row('Timer').level, 'emulated')
        status, out = self.tool('write')
        self.assertEqual(status, 1)
        self.assertIn("a run on 'zero', which has no manifest", out)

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
        self.log.write_text('boot\ntimer: 5 ok\n')

    def record(self, *more, test='timer_board', board='pi'):
        return self.tool('record', board, test, str(self.log), '--date', '2026-12-23', *more)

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
        self.assertIn('Last recorded run on the board: `timer_board`, passed, 2026-12-23', text)

    def test_a_log_without_an_expected_line_is_a_failure(self):
        self.log.write_text('boot\ntimer: none ok\n')
        _, out = self.record()
        self.assertEqual(self.stored()[0]['result'], 'failed')
        self.assertIn('not in the log: timer: [0-9]+ ok', out)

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


if __name__ == '__main__':
    unittest.main()
