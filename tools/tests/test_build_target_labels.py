"""tools/tests/build_target_labels.py --check: every ctest test names what `check.py test`
builds for it, or is held in the ratchet; the ratchet only shrinks. Run on a fixture
build tree and ratchet, with ctest's test list given."""
import contextlib
import importlib.util
import io
import json
from pathlib import Path
import tempfile
import unittest

TOOL = Path(__file__).resolve().parent / 'build_target_labels.py'
spec = importlib.util.spec_from_file_location('build_target_labels', TOOL)
btl = importlib.util.module_from_spec(spec)
spec.loader.exec_module(btl)


def test(name, command=None, labels=None):
    props = [{'name': 'LABELS', 'value': labels}] if labels is not None else []
    return {'name': name, 'command': command or [], 'properties': props}


class Check(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name)
        self.build = self.root / 'build' / 'linux-gcc'
        sub = self.build / 'vtr' / 'web-app'
        sub.mkdir(parents=True)
        # ctest's JSON omits the command of a binary not built yet; the file names it.
        (sub / 'CTestTestfile.cmake').write_text(
            'add_test([=[m1_sim_week]=] "%s/m1_sim" "seven virtual days")\n' % sub)
        self.ratchet = self.root / 'unlabelled.json'
        self.tests = [
            test('core_test', labels=['build-target:core_test']),
            test('regs_refused_1', ['/usr/bin/g++-14', '-fsyntax-only'], ['build-nothing']),
            test('tcp_test', [str(self.build / 'vtr' / 'tcp' / 'tcp_test')]),
            test('m1_sim_week', labels=['m1', 'sim']),
            test('m1_linux_tap', ['/usr/bin/python3', 'm1_test.py'], ['m1', 'netns']),
            test('odd', ['/usr/bin/python3', 'x.py'], ['build-target:a b']),
        ]

    def tearDown(self):
        self.tmp.cleanup()

    def run_check(self, held, prune=False):
        self.ratchet.write_text(json.dumps({'_doc': 'x', 'linux-gcc': held}))
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            code = btl.cmd_check('linux-gcc', str(self.ratchet), prune, root=str(self.root),
                                 tests=self.tests)
        return code, out.getvalue().splitlines()

    def test_only_tests_naming_no_target_are_found(self):
        code, lines = self.run_check([])
        self.assertEqual(code, 1)
        failed = sorted(l.split()[1].rstrip(':') for l in lines if l.startswith('[FAIL]'))
        self.assertEqual(failed, ['m1_linux_tap', 'odd'])
        self.assertIn('invalid build-target label', next(l for l in lines if ' odd:' in l))
        self.assertEqual(lines[-1], 'build_target_labels: 2 of 6 linux-gcc tests name no '
                         'targets, 0 held in the ratchet')

    def test_held_tests_pass(self):
        code, lines = self.run_check(['m1_linux_tap', 'odd'])
        self.assertEqual(code, 0, lines)
        self.assertEqual(len(lines), 1)

    def test_a_held_test_that_names_its_targets_now_fails(self):
        code, lines = self.run_check(['m1_linux_tap', 'odd', 'core_test', 'gone_test'])
        self.assertEqual(code, 1)
        stale = sorted(l.split()[1].rstrip(':') for l in lines
                       if l.startswith('[FAIL]') and 'held in the ratchet' in l)
        self.assertEqual(stale, ['core_test', 'gone_test'])

    def test_prune_drops_the_stale_entries(self):
        code, lines = self.run_check(['core_test', 'm1_linux_tap', 'odd'], prune=True)
        self.assertEqual(code, 0, lines)
        self.assertIn('dropped 1 tests', lines[0])
        self.assertEqual(json.loads(self.ratchet.read_text()),
                         {'_doc': 'x', 'linux-gcc': ['m1_linux_tap', 'odd']})

    def test_prune_still_fails_on_a_new_unlabelled_test(self):
        code, lines = self.run_check(['core_test', 'm1_linux_tap'], prune=True)
        self.assertEqual(code, 1)
        self.assertTrue(any(l.startswith('[FAIL] odd:') for l in lines), lines)


# An image that a link step's POST_BUILD makes, and a device tree of its own custom command;
# `app_run` is a target made of the image, as test_prep targets are.
NINJA = '''
build vtr/x/CMakeFiles/app.dir/app.o: CXX_COMPILER__x /s/app.cpp
build vtr/x/app.elf: LINK vtr/x/CMakeFiles/app.dir/app.o | vtr/y/liby.a || vtr/z/later.bin
  POST_BUILD = cd @B/vtr/x && @B/vtr/w/tool @B/vtr/x/app.elf --out=@B/vtr/x/app.img
build vtr/y/liby.a: LINK y.o
build vtr/x/board.dtb | ${cmake_ninja_workdir}vtr/x/board.dtb: CUSTOM_COMMAND /s/board.dts
build vtr/x/board_dtb: phony vtr/x/board.dtb
build vtr/z/later.bin: CUSTOM_COMMAND
build app_run: phony vtr/x/app.elf vtr/x/board_dtb
build vtr/w/tool: LINK tool.o
'''


class Covers(unittest.TestCase):
    """The labels cover each file of the build tree that the command names."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name)
        self.ratchet = self.root / 'unlabelled.json'
        self.ratchet.write_text('{}')
        self.build = self.tree('kvm-x86_64')

    def tree(self, preset):
        build = self.root / 'build' / preset
        build.mkdir(parents=True)
        (build / 'build.ninja').write_text(NINJA.replace('@B', str(build)))
        (build / 'CTestTestfile.cmake').write_text('')
        return build

    def check_one(self, labels, *files, form='%s'):
        command = ['python3', 'qemu_run.py'] + [form % (self.build / f) for f in files]
        lines = []
        code = btl.cmd_check('kvm-x86_64', str(self.ratchet), False, root=str(self.root),
                             tests=[test('t', command, ['build-target:' + l for l in labels] or
                                         ['build-nothing'])], out=lines.append)
        self.assertEqual(code, len(lines) > 1)
        return lines[0] if code else None

    def test_an_image_and_a_device_tree_each_need_their_label(self):
        files = 'vtr/x/app.img', 'vtr/x/board.dtb'
        self.assertIsNone(self.check_one(['app.elf', 'board_dtb'], *files))
        for one, other in (('app.elf', 'vtr/x/board.dtb'), ('board_dtb', 'vtr/x/app.img')):
            self.assertRegex(self.check_one([one], *files),
                             r'^\[FAIL\] t: its command names %s, which none' % other)

    def test_what_a_labelled_target_is_made_of_is_covered(self):
        self.assertIsNone(self.check_one(['app_run'], 'vtr/x/app.img', 'vtr/x/board.dtb',
                                         'vtr/y/liby.a', 'vtr/z/later.bin'))

    def test_a_program_that_a_post_build_runs_is_not_made_by_it(self):
        self.assertIn('names vtr/w/tool,', self.check_one(['app.elf'], 'vtr/w/tool'))

    def test_the_command_of_a_binary_not_built_yet_is_read_from_its_file(self):
        (self.build / 'CTestTestfile.cmake').write_text(
            'add_test([=[t]=] "%s/vtr/x/app.elf" "%s/vtr/x/board.dtb")\n' % (
                self.build, self.build))
        lines = []
        btl.cmd_check('kvm-x86_64', str(self.ratchet), False, root=str(self.root),
                      tests=[test('t', labels=['build-target:app.elf'])], out=lines.append)
        self.assertIn('names vtr/x/board.dtb,', lines[0])

    def test_a_file_inside_an_option_or_a_list_counts(self):
        for form in ('--image=%s', 'a,%s,b', 'run %s twice'):
            self.assertIn('names vtr/x/app.img,', self.check_one(
                ['board_dtb'], 'vtr/x/app.img', form=form))

    def test_a_test_that_builds_nothing_names_no_built_file(self):
        self.assertIn('names vtr/x/app.elf', self.check_one([], 'vtr/x/app.elf'))

    def test_a_file_that_no_step_makes_is_not_asked_for(self):
        # What the configure writes, a directory, a log that the test itself makes.
        self.assertIsNone(self.check_one(['board_dtb'], 'vtr-manifest.json', 'vtr/x', 'x.log'))

    def configured(self, *stale, bad=()):
        """cmd_configured's status and lines; `bad` presets have a test lacking a label."""
        def tests_of(preset, _root):
            app = str(self.root / 'build' / preset / 'vtr/x/app.img')
            return [test('t', ['python3', app],
                         ['build-target:' + ('board_dtb' if preset in bad else 'app.elf')])]
        real = btl.cmake_tests.ctest_stale
        self.addCleanup(setattr, btl.cmake_tests, 'ctest_stale', real)
        btl.cmake_tests.ctest_stale = lambda preset, _root: preset in stale
        lines = []
        return btl.cmd_configured(str(self.ratchet), str(self.root), tests_of,
                                  lines.append), lines

    def test_every_configured_preset_without_an_operating_system_is_checked(self):
        self.tree('linux-gcc')
        status, lines = self.configured()
        self.assertEqual(status, 0, lines)
        self.assertIn('build_target_labels: 0 of 1 kvm-x86_64 tests name no targets, 0 held in '
                      'the ratchet', lines)
        self.assertIn('[skip] build_target_labels: qemu-riscv32 is not configured', lines)
        self.assertEqual(self.configured(bad=['kvm-x86_64'])[0], 1)

    def test_a_tree_older_than_a_cmake_change_is_skipped_but_not_linux_gcc(self):
        self.tree('linux-gcc')
        status, lines = self.configured('kvm-x86_64', bad=['kvm-x86_64'])
        self.assertEqual(status, 0)
        self.assertIn('[skip] build_target_labels: kvm-x86_64 predates a CMake change '
                      '(configure it)', lines)
        self.assertEqual(self.configured('linux-gcc')[0], 1)

    def test_without_linux_gcc_the_check_fails(self):
        status, lines = self.configured()
        self.assertEqual(status, 1)
        self.assertEqual(lines[0], '[FAIL] build_target_labels: linux-gcc is not configured')


if __name__ == '__main__':
    unittest.main()
