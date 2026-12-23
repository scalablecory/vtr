"""tools/build_at.py (`check.py build --at REV --out DIR`): a past revision's binaries from a
small CMake repository of the test's own, the caller's tree left alone, and the temporary
worktree gone after a success, a failed build, a stop and, at the next run, a SIGKILL.
Mutations: tools/tests/check_mutations.json."""
import fcntl
import json
import os
from pathlib import Path
import shutil
import signal
import subprocess
import sys
import tempfile
import time
import unittest

TOOLS = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(TOOLS))
import build_at  # noqa: E402
import check  # noqa: E402

CMAKE = '''cmake_minimum_required(VERSION 3.20)
project(x C)
add_executable(hello hello.c)
add_custom_target(slow COMMAND sh ${CMAKE_SOURCE_DIR}/slow.sh)
add_custom_command(OUTPUT board.dtb COMMAND echo tree > board.dtb)
add_custom_target(board_dtb DEPENDS board.dtb)
'''
PRESETS = {'version': 3, 'configurePresets': [
    {'name': 'base', 'hidden': True},
    {'name': 'host', 'generator': 'Ninja', 'binaryDir': '${sourceDir}/build/${presetName}'}],
    'buildPresets': [{'name': 'host', 'configurePreset': 'host'}]}
# build_at on the fixture, in a process of its own: ROOT BASE REV TARGET OUT.
RUN = ('import sys; sys.path.insert(0, %r); import build_at, check\n'
       'root, base, rev, target, out = sys.argv[1:]\n'
       'build_at.build(check, rev, "host", [target], out, root, base)\n' % str(TOOLS))


@unittest.skipUnless(shutil.which('ninja') and shutil.which('cmake'), 'no cmake or ninja')
class BuildAt(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.tmp = Path(tmp.name)
        self.root, self.base, self.out = self.tmp / 'repo', self.tmp / 'at', self.tmp / 'out'
        self.root.mkdir()
        self.git('init', '-q')
        (self.root / '.gitignore').write_text('build/\n')
        (self.root / 'CMakeLists.txt').write_text(CMAKE)
        self.started = self.tmp / 'started'
        (self.root / 'slow.sh').write_text(
            'echo $$ > "%s.part"\nmv "%s.part" "%s"\nexec sleep 60\n' % ((self.started,) * 3))
        (self.root / 'CMakePresets.json').write_text(json.dumps(PRESETS))
        self.first = self.commit('old')
        self.commit('new')

    def git(self, *args):
        return subprocess.run(['git', '-C', str(self.root), '-c', 'user.name=t', '-c',
                               'user.email=t@example.invalid'] + list(args), check=True,
                              capture_output=True, text=True).stdout.strip()

    def commit(self, word):
        (self.root / 'hello.c').write_text(
            '#include <stdio.h>\nint main(void) { return puts("%s") < 0; }\n' % word)
        self.git('add', '-A')
        self.git('commit', '-qm', word)
        return self.git('rev-parse', 'HEAD')

    def build(self, rev=None, targets=('hello',), preset='host', out=None):
        return build_at.build(check, rev or self.first, preset, list(targets),
                              str(out or self.out), str(self.root), str(self.base))

    def assert_no_worktree(self):
        self.assertEqual(os.listdir(self.base), [])
        self.assertEqual(len(self.git('worktree', 'list').splitlines()), 1)

    def test_the_old_binary_is_built_and_the_tree_left_alone(self):
        (self.root / 'hello.c').write_text('not C: an edit in progress\n')
        self.assertEqual(self.build(targets=['hello', 'board_dtb']),
                         [str(self.out / 'board.dtb'), str(self.out / 'hello')])
        done = subprocess.run([str(self.out / 'hello')], capture_output=True, text=True)
        self.assertEqual(done.stdout, 'old\n')
        self.assertFalse((self.root / 'build').exists())
        self.assertEqual(self.git('status', '--porcelain'), 'M hello.c')
        self.assert_no_worktree()

    def failure(self, **kwargs):
        with self.assertRaises(build_at.Failed) as e:
            self.build(**kwargs)
        return e.exception

    def test_what_cannot_be_built_is_said_and_leaves_no_worktree(self):
        (self.root / 'hello.c').write_text('int main(void) { return missing_name; }\n')
        self.git('commit', '-qam', 'broken')
        e = self.failure(rev='HEAD')
        self.assertIn('build at', e.why)
        self.assertIn('missing_name', ' '.join(e.excerpt))
        self.assertTrue(Path(e.log).is_file())
        self.assertEqual(Path(e.log).parent, self.out)
        self.assert_no_worktree()
        e = self.failure(preset='later')
        self.assertTrue(e.why.endswith('has no preset later; its presets: host'), e.why)
        self.assert_no_worktree()
        self.assertIn('no commit nosuch', self.failure(rev='nosuch').why)

    def test_the_caller_s_build_directory_is_refused(self):
        self.assertIn('does not write to', self.failure(out=self.root / 'build' / 'old').why)
        self.assertFalse((self.root / 'build').exists())

    def start_slow(self):
        p = subprocess.Popen([sys.executable, '-c', RUN, str(self.root), str(self.base),
                              self.first, 'slow', str(self.out)], stderr=subprocess.DEVNULL,
                             start_new_session=True)

        def end():
            if p.poll() is None:
                p.kill()
            p.wait()
        self.addCleanup(end)
        limit = time.monotonic() + 60
        while not self.started.exists():
            self.assertIsNone(p.poll(), 'the build ended')
            self.assertLess(time.monotonic(), limit, 'the build did not start')
            time.sleep(0.02)
        return p

    def test_a_stopped_run_ends_its_build_and_removes_its_worktree(self):
        for how in (signal.SIGTERM, signal.SIGINT):
            p = self.start_slow()
            p.send_signal(how)
            self.assertNotEqual(p.wait(timeout=30), 0)
            self.assert_no_worktree()
            self.assertFalse(Path('/proc', self.started.read_text().strip()).exists())
            self.started.unlink()

    def test_a_killed_run_s_worktree_is_removed_by_the_next_and_no_other(self):
        p = self.start_slow()
        running = os.listdir(self.base)
        self.assertEqual(build_at.remove_leftovers(str(self.root), str(self.base)), 0)
        self.assertEqual(os.listdir(self.base), running)  # its run holds it
        p.kill()
        p.wait()
        name = build_at.prefix(str(self.root))
        owner = {'made_by': build_at.OWNER, 'root': str(self.tmp / 'another')}
        for other, text in ((name + 'no-owner', None), (name + 'not-json', 'mine'),
                            (name + 'another', json.dumps(owner)),
                            ('user-files', json.dumps(dict(owner, root=str(self.root))))):
            (self.base / other).mkdir()
            if text is not None:
                (self.base / other / 'owner').write_text(text)
        self.build()
        self.assertEqual(sorted(os.listdir(self.base)), sorted(
            [name + 'no-owner', name + 'not-json', name + 'another', 'user-files']))
        self.assertEqual(len(self.git('worktree', 'list').splitlines()), 1)

    def test_a_locked_owner_file_is_not_taken(self):
        path = self.base / (build_at.prefix(str(self.root)) + 'held')
        path.mkdir(parents=True)
        with open(path / 'owner', 'w', encoding='utf-8') as f:
            json.dump({'made_by': build_at.OWNER, 'root': os.path.realpath(self.root)}, f)
            f.flush()
            fcntl.flock(f, fcntl.LOCK_EX)
            self.assertEqual(build_at.remove_leftovers(str(self.root), str(self.base)), 0)
            self.assertTrue(path.exists())
        self.assertEqual(build_at.remove_leftovers(str(self.root), str(self.base)), 1)
        self.assertFalse(path.exists())


if __name__ == '__main__':
    unittest.main()
