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
from unittest import mock

TOOLS = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(TOOLS))
import build_at  # noqa: E402
import check  # noqa: E402

CMAKE = '''cmake_minimum_required(VERSION 3.20)
project(x C)
add_executable(hello hello.c)
add_library(part OBJECT hello.c)
add_custom_target(slow COMMAND sh ${CMAKE_SOURCE_DIR}/slow.sh)
add_custom_command(OUTPUT board.dtb COMMAND echo tree > board.dtb)
add_custom_target(board_dtb DEPENDS board.dtb)
'''
PRESETS = {'version': 3, 'configurePresets': [
    {'name': 'base', 'hidden': True},
    {'name': 'host', 'generator': 'Ninja', 'binaryDir': '${sourceDir}/build/${presetName}'}],
    'buildPresets': [{'name': 'host', 'configurePreset': 'host'}]}
# build_at on the fixture, in a process of its own: ROOT BASE REV TARGET OUT.
# A shell's background job (`ci.sh deps &`) inherits an ignored SIGINT, which Python keeps.
RUN = ('import signal; signal.signal(signal.SIGINT, signal.default_int_handler)\n'
       'import sys; sys.path.insert(0, %r); import build_at, check\n'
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

    def test_a_patch_is_built_in_a_worktree_and_the_tree_left_alone(self):
        change = self.tmp / 'a.patch'
        (self.root / 'hello.c').write_text((self.root / 'hello.c').read_text().replace(
            'new', 'tried') + '\n \n')  # white space that git warns of
        (self.root / 'more.h').write_text('a new file\n')
        self.git('add', 'more.h')
        change.write_text(self.git('diff', 'HEAD') + '\n')
        self.git('reset', '-q', '--hard')
        with build_at.patched('HEAD', str(change), str(self.root), str(self.base)) as (sha, tree):
            self.assertEqual(sha, self.git('rev-parse', 'HEAD'))
            self.assertTrue(Path(tree, 'more.h').exists())
            self.out.mkdir()
            build_at.in_worktree(check, sha, 'host', ['hello'], str(self.out), tree)
        self.assertEqual(subprocess.run([str(self.out / 'hello')], capture_output=True,
                                        text=True).stdout, 'tried\n')
        self.assertEqual(self.git('status', '--porcelain'), '')
        self.assert_no_worktree()
        with self.assertRaises(build_at.Failed) as e:
            with build_at.patched(self.first, str(change), str(self.root), str(self.base)):
                self.fail('it applied')
        self.assertIn('does not apply to ' + self.first[:12], e.exception.why)
        self.assertIn('hello.c', ' '.join(e.exception.excerpt))
        self.assert_no_worktree()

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

    def cached(self, *targets, rev=None):
        """({target: its files' names}, what was built) of build_at.cached."""
        dirs, built = build_at.cached(check, rev or self.first, 'host', targets,
                                      str(self.root), str(self.base))
        self.assertEqual(os.listdir(self.base), [])
        self.assertTrue(all(d.startswith(str(self.root / 'build' / 'bases')) for d in
                            dirs.values()))
        return {t: sorted(os.listdir(d)) for t, d in dirs.items()}, built

    def test_a_kept_base_is_not_built_again_and_a_missing_target_is_added(self):
        self.assertEqual(self.cached('hello'), ({'hello': ['hello']}, ['hello']))
        both = {'hello': ['hello'], 'board_dtb': ['board.dtb']}
        self.assertEqual(self.cached('hello', 'board_dtb'), (both, ['board_dtb']))
        with mock.patch.object(build_at, 'build_each', side_effect=AssertionError):
            self.assertEqual(self.cached('hello', 'board_dtb'), (both, []))

    def test_another_revision_or_toolchain_is_another_base(self):
        self.cached('hello')
        self.assertEqual(self.cached('hello', rev=self.git('rev-parse', 'HEAD'))[1], ['hello'])
        with mock.patch.object(build_at, 'toolchain', return_value='another'):
            self.assertEqual(self.cached('hello')[1], ['hello'])

    def test_the_toolchain_s_name_changes_with_a_compiler(self):
        tool = self.tmp / 'g++'
        tool.write_text('1')
        with mock.patch.object(build_at, 'TOOLCHAIN', (str(tool),)):
            before = build_at.toolchain()
            self.assertEqual(build_at.toolchain(), before)
            os.utime(tool, (1, 1))
            self.assertNotEqual(build_at.toolchain(), before)

    def test_the_revisions_used_last_are_kept(self):
        def each(_, rev, preset, targets, out, *rest):
            Path(out, 'x').write_text(rev)
            return {'x': [str(Path(out, 'x'))]}
        self.base.mkdir()
        with mock.patch.object(build_at, 'build_each', side_effect=each):
            for rev in 'abcad':
                self.cached('x', rev=rev)
                time.sleep(0.01)  # the times of use order them
        kept = sorted(p.name[0] for p in (self.root / 'build' / 'bases').iterdir())
        self.assertEqual(kept, ['a', 'c', 'd'])

    def test_a_base_that_does_not_build_is_not_kept_and_its_log_is(self):
        with self.assertRaises(build_at.Failed) as e:
            self.cached('nosuch')
        self.assertEqual(Path(e.exception.log).parent, self.root / 'build' / 'logs')
        self.assertIn('nosuch', Path(e.exception.log).read_text())
        self.assertEqual(self.cached('hello')[1], ['hello'])

    def test_an_object_library_s_object_is_found(self):
        self.assertEqual(self.cached('part')[0], {'part': ['hello.c.o']})

    def test_the_built_file_is_the_phony_target_s_input(self):
        for query, target, want in (
                ('web_app:\n  input: phony\n    platforms/x/web_app\n  outputs:\n', 'web_app',
                 '/b/platforms/x/web_app'), ('f.o:\n  input: CXX\n', 'f.o', '/b/f.o')):
            with mock.patch.object(build_at.subprocess, 'run', return_value=(
                    subprocess.CompletedProcess([], 0, query, ''))):
                self.assertEqual(build_at.built_file('/b', target), want)


if __name__ == '__main__':
    unittest.main()
