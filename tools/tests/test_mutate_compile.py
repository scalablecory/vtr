"""tools/mutate/compile.py: the compile pre-pass's pieces, with a compile database of the
test's own."""
import contextlib
import importlib
import importlib.util
import io
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import time
import unittest
from unittest.mock import patch

TOOLS = Path(__file__).resolve().parents[1]


def load(name):
    """tools/mutate/NAME, imported by path under the package name vtr_mutate (a plain
    `mutate` could be another tool's module in one discover run)."""
    if 'vtr_mutate' not in sys.modules:
        s = importlib.util.spec_from_file_location(
            'vtr_mutate', TOOLS / 'mutate' / '__init__.py',
            submodule_search_locations=[str(TOOLS / 'mutate')])
        pkg = importlib.util.module_from_spec(s)
        sys.modules['vtr_mutate'] = pkg
        s.loader.exec_module(pkg)
    return importlib.import_module('vtr_mutate.' + name)


build = load('compile')
shown = load('shown')
with tempfile.TemporaryDirectory() as _d:
    SHOWN = shown.works(_d)


class Compile(unittest.TestCase):
    """The compile pre-pass's pieces, with a compile database of the test's own."""

    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.d = self.dir.name
        Path(self.d, 'h.hpp').write_text('inline int h() { return 1; }\n')
        Path(self.d, 'a.cpp').write_text('#include "h.hpp"\nint f() { return h(); }\n')
        Path(self.d, 'other.cpp').write_text('int g() { return 2; }\n')
        Path(self.d, 'compile_commands.json').write_text(json.dumps([
            {'directory': self.d, 'file': os.path.join(self.d, f), 'output': f + '.o',
             'command': '/usr/bin/g++-14 -Werror -MD -MT %s.o -MF %s.d -o %s.o -c %s'
                        % (f, f, f, os.path.join(self.d, f))}
            for f in ('other.cpp', 'a.cpp')]))
        self.db = build.CompileDb(self.d)

    def tearDown(self):
        self.dir.cleanup()

    def test_syntax_command_writes_nothing(self):
        cmd = build.syntax_command(self.db.units[0])
        self.assertEqual(cmd[:2], ['/usr/bin/g++-14', '-Werror'])
        self.assertEqual(cmd[cmd.index('-o') + 1], os.devnull)
        for flag in ('-MD', '-MT', '-MF', 'other.cpp.o', 'other.cpp.d'):
            self.assertNotIn(flag, cmd)

    def test_a_header_finds_a_unit_that_includes_it(self):
        self.assertEqual(self.db.unit_for(os.path.join(self.d, 'h.hpp'))['file'],
                         os.path.join(self.d, 'a.cpp'))
        self.assertIsNone(self.db.unit_for(os.path.join(self.d, 'nobody.hpp')))

    def test_ninja_deps_name_the_including_units(self):
        text = ('other.cpp.o: #deps 2, deps mtime 1 (VALID)\n    other.cpp\n    h.hpp\n\n'
                'a.cpp.o: #deps 1, deps mtime 1 (VALID)\n    a.cpp\n\n')
        self.assertEqual(build.parse_ninja_deps(text),
                         {'other.cpp.o': ['other.cpp', 'h.hpp'], 'a.cpp.o': ['a.cpp']})
        Path(self.d, '.ninja_deps').write_text('')
        self.db._deps = {os.path.join(self.d, 'other.cpp.o'): {os.path.join(self.d, 'h.hpp')}}
        self.assertEqual(self.db.unit_for(os.path.join(self.d, 'h.hpp'))['file'],
                         os.path.join(self.d, 'other.cpp'))

    def test_a_unit_of_the_test_is_preferred(self):
        Path(self.d, 'other.cpp').write_text('#include "h.hpp"\n')
        units = json.loads(Path(self.d, 'compile_commands.json').read_text())
        units[1]['output'] = 'CMakeFiles/t.dir/a.cpp.o'
        Path(self.d, 'compile_commands.json').write_text(json.dumps(units))
        db = build.CompileDb(self.d)
        self.assertEqual(db.unit_for(os.path.join(self.d, 'h.hpp'))['file'],
                         os.path.join(self.d, 'other.cpp'))
        self.assertEqual(db.unit_for(os.path.join(self.d, 'h.hpp'), 't')['file'],
                         os.path.join(self.d, 'a.cpp'))

    @unittest.skipUnless(os.path.exists('/usr/bin/g++-14'), 'needs g++-14')
    def test_a_header_mutant_is_compiled_through_its_unit(self):
        h = os.path.join(self.d, 'h.hpp')
        self.assertEqual(build.compile_check(h, self.db)[0], 'built')
        Path(h).write_text('inline int h() { return 1 }\n')
        verdict, why = build.compile_check(h, self.db)
        self.assertEqual(verdict, 'invalid')
        self.assertIn('a.cpp', why)
        self.assertFalse(list(Path(self.d).glob('*.o')))

    def test_a_header_is_compiled_through_every_unit_of_the_test_that_includes_it(self):
        # t's template body is instantiated in t's second source only: a mutant that breaks
        # it compiles in the first.
        h = os.path.join(self.d, 'h.hpp')
        Path(h).write_text('template <class T> int t(T x) { return x + 1; }\n')
        Path(self.d, 'a.cpp').write_text('#include "h.hpp"\nint f() { return 1; }\n')
        Path(self.d, 'b.cpp').write_text('#include "h.hpp"\nint k() { return t(1); }\n')
        units = json.loads(Path(self.d, 'compile_commands.json').read_text())
        b = dict(units[1], file=os.path.join(self.d, 'b.cpp'), output='CMakeFiles/t.dir/b.cpp.o',
                 command=units[1]['command'].replace('a.cpp', 'b.cpp'))
        c = dict(b, file=os.path.join(self.d, 'other.cpp'), output='CMakeFiles/t.dir/c.cpp.o')
        units[1]['output'] = 'CMakeFiles/t.dir/a.cpp.o'
        Path(self.d, 'compile_commands.json').write_text(json.dumps(units + [b, c]))
        db = build.CompileDb(self.d)
        db._deps = {os.path.join(self.d, 'CMakeFiles/t.dir', f + '.o'): {h}
                    for f in ('a.cpp', 'b.cpp')}
        self.assertEqual([os.path.basename(u['file']) for u in db.units_for(h, 't')],
                         ['a.cpp', 'b.cpp'])
        # Another test's, or no test: the first unit alone, as before.
        self.assertEqual([os.path.basename(u['file']) for u in db.units_for(h, 'u')], ['a.cpp'])
        self.assertEqual(len(db.units_for(h)), 1)
        self.assertEqual(db.units_for(os.path.join(self.d, 'nobody.hpp'), 't'), [])
        if not os.path.exists('/usr/bin/g++-14'):
            self.skipTest('needs g++-14')
        self.assertEqual(build.compile_check(h, db, 't')[0], 'built')
        Path(h).write_text('template <class T> int t(T x) { return x.size(); }\n')
        self.assertEqual(build.compile_check(h, db, 'u')[0], 'built')  # a.cpp alone
        verdict, why = build.compile_check(h, db, 't')
        self.assertEqual(verdict, 'invalid')
        self.assertIn('(b.cpp)', why)

    def test_unplaceable_files_are_unchecked(self):
        Path(self.d, 'x.txt').write_text('')
        self.assertEqual(build.compile_check(os.path.join(self.d, 'x.txt'), self.db)[0],
                         'unchecked')
        Path(self.d, 'lone.cpp').write_text('')
        self.assertEqual(build.compile_check(os.path.join(self.d, 'lone.cpp'), self.db)[0],
                         'unchecked')


@unittest.skipUnless(os.path.exists('/usr/bin/g++-14'), 'needs g++-14')
class Pass(unittest.TestCase):
    """compile_pass over a tree of the test's own, its database in build/linux-gcc/."""

    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        root = self.root = self.dir.name
        Path(root, 'a.cpp').write_text('int f() { return 1; }\n')
        Path(root, 'b.cpp').write_text('#include "made_by_the_build.hpp"\n'
                                       'int g() { return 2; }\n')
        os.makedirs(os.path.join(root, 'build', 'linux-gcc'))
        Path(root, 'build', 'linux-gcc', 'compile_commands.json').write_text(json.dumps([
            {'directory': root, 'file': os.path.join(root, f), 'output': f + '.o',
             'command': '/usr/bin/g++-14 -o %s.o -c %s' % (f, os.path.join(root, f))}
            for f in ('a.cpp', 'b.cpp')]))
        self.tree = load('apply').Tree(root, os.path.join(root, 'save'))

    def tearDown(self):
        self.dir.cleanup()

    def test_a_broken_mutant_is_invalid_and_one_whose_unit_never_built_is_unchecked(self):
        muts = [(0, {'file': 'a.cpp', 'from': 'return 1;', 'to': 'return 1'}),
                (1, {'file': 'a.cpp', 'from': 'return 1;', 'to': 'return 3;'}),
                (2, {'file': 'b.cpp', 'from': 'return 2;', 'to': 'return 2'})]
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            keep, invalid = build.compile_pass(muts, 'linux-gcc', self.tree)
        self.assertEqual(invalid, 1, out.getvalue())
        self.assertEqual([i for i, _ in keep], [1, 2])
        self.assertIn('[INVALID] #0 ', out.getvalue())
        self.assertIn('3 mutant(s), 1 built, 1 did not, 1 unchecked', out.getvalue())
        self.assertEqual(Path(self.root, 'a.cpp').read_text(), 'int f() { return 1; }\n')

    def test_without_namespaces_each_mutant_is_written_in_turn(self):
        with patch.object(build.shown, 'works', return_value=False), \
                patch.object(build.shown, 'command', side_effect=AssertionError('shown')):
            self.test_a_broken_mutant_is_invalid_and_one_whose_unit_never_built_is_unchecked()
        self.assertEqual(set(self.tree.mutants), {'a.cpp', 'b.cpp'})

    def compiler(self, script):
        """Puts a shell script in the place of the compiler of a.cpp ($1)."""
        Path(self.root, 'cc').write_text('#!/bin/sh\n' + script)
        Path(self.root, 'cc').chmod(0o755)
        Path(self.root, 'build', 'linux-gcc', 'compile_commands.json').write_text(json.dumps([
            {'directory': self.root, 'file': os.path.join(self.root, 'a.cpp'), 'output': 'a.o',
             'command': './cc %s' % os.path.join(self.root, 'a.cpp')}]))

    def run_pass(self, count, **kwargs):
        muts = [(n, {'file': 'a.cpp', 'from': 'return 1;', 'to': 'return %d;' % (n + 2)})
                for n in range(count)]
        with contextlib.redirect_stdout(io.StringIO()) as out:
            build.compile_pass(muts, 'linux-gcc', self.tree, **kwargs)
        return out.getvalue()

    @unittest.skipUnless(SHOWN, 'no user and mount namespaces here')
    def test_each_compiler_sees_its_mutant_alone_and_the_file_stays_whole(self):
        # The second name of the file, not under any mount, has what the checkout has.
        os.link(os.path.join(self.root, 'a.cpp'), os.path.join(self.root, 'same'))
        self.compiler('sleep 0.1; cat "$1" >> seen; cat same >> whole\n')
        self.assertIn('4 built', self.run_pass(4))
        seen = Path(self.root, 'seen').read_text().splitlines()
        self.assertEqual(sorted(seen), ['int f() { return %d; }' % n for n in range(2, 6)])
        self.assertEqual(set(Path(self.root, 'whole').read_text().splitlines()),
                         {'int f() { return 1; }'})
        self.assertEqual(self.tree.mutants, {})  # nothing that git could have been given

    @unittest.skipUnless(SHOWN, 'no user and mount namespaces here')
    def test_no_more_compilers_run_at_once_than_jobs(self):
        # Each waits for a second one, so that two do run at once, and writes how many it saw.
        self.compiler('mkdir run.$$; i=0\n'
                      'while [ $(ls -d run.* | wc -l) -lt 2 ] && [ $i -lt 15 ]; do\n'
                      '    sleep 0.1; i=$((i + 1)); done\n'
                      'sleep 0.1; ls -d run.* | wc -l >> most; rmdir run.$$\n')
        self.run_pass(6, jobs=2)
        counts = Path(self.root, 'most').read_text().split()
        self.assertEqual((len(counts), max(counts)), (6, '2'))

    def test_the_mutants_share_the_time_that_passed(self):
        self.compiler('sleep 0.2\n')
        log = Log()
        began = time.monotonic()
        self.run_pass(4, log=log)
        passed = time.monotonic() - began
        self.assertEqual(len(log.seconds), 4)
        self.assertLessEqual(sum(log.seconds), passed)
        self.assertGreater(sum(log.seconds), 0.2)

    def test_what_the_time_leaves_is_unchecked_and_counted_and_starts_no_compiler(self):
        self.compiler('echo x >> ran\n')
        log = Log()
        out = self.run_pass(3, log=log, until=time.monotonic())
        self.assertIn('3 mutant(s), 0 built, 0 did not, 3 unchecked (3 of them left when', out)
        self.assertFalse(Path(self.root, 'ran').exists())
        self.assertEqual(log.seconds, [])  # nothing for the next estimate
        self.assertNotIn('left when', self.run_pass(3, log=log, until=time.monotonic() + 60))
        self.assertEqual(len(log.seconds), 3)

    def test_a_compiler_that_runs_when_the_time_is_over_is_ended(self):
        self.compiler('sleep 4\n')  # which passes, when it is let
        out = self.run_pass(2, jobs=1, until=time.monotonic() + 0.5)
        self.assertIn('2 unchecked (2 of them left when', out)

    def test_one_that_fails_as_the_time_ends_is_not_called_invalid(self):
        # Whether its unit builds without the mutant is not known then.
        until = time.monotonic() + 60
        self.compiler('exit 1\n')
        real = build.compile_check

        def late(*args):
            args[-1].until = 0
            return real(*args)
        with patch.object(build, 'compile_check', late):
            out = self.run_pass(1, until=until)
        self.assertIn('0 did not, 1 unchecked', out)

    def test_a_folder_that_its_preset_has_left_behind_is_configured_first(self):
        class Check:
            """In check.py's place."""
            ROOT, asked = self.root, []
            configured_here = staticmethod(lambda preset: preset != 'new')

            @staticmethod
            def ensure_configured(preset):
                Check.asked.append(preset)
        muts = [(0, {'file': 'a.cpp', 'from': 'return 1;', 'to': 'return 3;', **more})
                for more in ({'test': 't'}, {'test': 't', 'preset': 'new'},
                             {'cmd': 'x', 'preset': 'script'})]
        with patch.dict(sys.modules, check=Check), contextlib.redirect_stdout(io.StringIO()):
            build.compile_pass(muts, 'linux-gcc', self.tree)
            self.assertEqual(Check.asked, [])  # a tree without the tool
            Path(self.root, 'tools').mkdir()
            Path(self.root, 'tools/check.py').write_text('')
            build.compile_pass(muts, 'linux-gcc', self.tree)
            self.assertEqual(Check.asked, ['linux-gcc'])  # a script's test builds nothing
            Check.ROOT = '/another'
            build.compile_pass(muts, 'linux-gcc', self.tree)
        self.assertEqual(Check.asked, ['linux-gcc'])

    def test_a_stopped_pass_starts_no_compiler_that_waits(self):
        self.compiler('echo x >> ran; sleep 0.2\n')
        db = build.CompileDb(os.path.join(self.root, 'build', 'linux-gcc'))
        with self.assertRaises(KeyboardInterrupt), build.Pool(self.root, 1) as pool:
            for _ in range(5):
                pool.start(db.units[0], db, None, None)
            raise KeyboardInterrupt
        ran = Path(self.root, 'ran')
        self.assertLess(len(ran.read_text().split()) if ran.exists() else 0, 5)


class Log:
    """In a times.Recorder's place."""

    def __init__(self):
        self.seconds = []

    def compile(self, _, seconds):
        self.seconds.append(seconds)


@unittest.skipUnless(shutil.which('ninja') and shutil.which('ccache')
                     and os.path.exists('/usr/bin/g++-14'), 'needs ninja, ccache and g++-14')
class Cache(unittest.TestCase):
    """The build finds what the pass compiled. The cache is the test's own."""

    def setUp(self):
        d = tempfile.TemporaryDirectory()
        self.addCleanup(d.cleanup)
        self.root = Path(d.name).resolve()
        self.build = self.root / 'build' / 'linux-gcc'
        self.build.mkdir(parents=True)
        self.log = self.root / 'log'
        for name, value in (('CCACHE_DIR', str(self.root / 'cache')),
                            ('CCACHE_LOGFILE', str(self.log))):
            p = patch.dict(os.environ, {name: value})
            p.start()
            self.addCleanup(p.stop)
        (self.root / 'h.hpp').write_text('inline int h() { return 1; }\n')
        (self.root / 'a.cpp').write_text('#include "h.hpp"\nint f() { return h(); }\n')
        self.rule('ccache /usr/bin/g++-14 -MD -MT $out -MF $out.d -o $out -c $in')
        self.tree = load('apply').Tree(str(self.root))

    def rule(self, command):
        (self.build / 'build.ninja').write_text(
            'rule cxx\n  command = %s\n  depfile = $out.d\n  deps = gcc\n'
            'build t.dir/a.o: cxx %s/a.cpp\n' % (command, self.root))
        (self.build / 'compile_commands.json').write_text(json.dumps([
            {'directory': str(self.build), 'file': str(self.root / 'a.cpp'),
             'output': 't.dir/a.o',
             'command': '/usr/bin/g++-14 -o t.dir/a.o -c %s/a.cpp' % self.root}]))

    def compiled(self):
        """How many times a compiler ran since the last call, by ccache's log."""
        text = self.log.read_text() if self.log.exists() else ''
        self.log.write_text('')
        return text.count('Result: cache_miss')

    def test_the_oracle_s_build_takes_the_object_of_the_pass(self):
        subprocess.run(['ninja', '-C', str(self.build)], check=True, capture_output=True)
        self.assertEqual(self.compiled(), 1)
        m = {'file': 'h.hpp', 'from': 'return 1;', 'to': 'return 22;', 'test': 't'}
        built = self.build / 't.dir' / 'a.o'
        before = built.read_bytes()
        for again in (1, 0):  # an entry that compiled before is not compiled again
            with contextlib.redirect_stdout(io.StringIO()) as out:
                build.compile_pass([(0, m)], 'linux-gcc', self.tree)
            self.assertIn('1 built', out.getvalue())
            self.assertEqual(self.compiled(), again)
        self.assertEqual(built.read_bytes(), before)  # the build's own object is not touched
        load('apply').with_mutant(m, self.tree, lambda _: subprocess.run(
            ['ninja', '-C', str(self.build)], check=True, capture_output=True))
        self.assertEqual(self.compiled(), 0)
        self.assertNotEqual(built.read_bytes(), before)

    def test_a_build_without_the_cache_is_compiled_for_its_errors_alone(self):
        db = build.CompileDb(str(self.build))
        self.assertIn('-MF', db.cached_command(db.units[0]))
        cmd = build.compile_command(db.units[0], db, '/x')
        self.assertEqual((cmd[cmd.index('-o') + 1], cmd[cmd.index('-MF') + 1],
                          cmd[cmd.index('-MT') + 1]), ('/x.o', '/x.d', 't.dir/a.o'))
        for rule in ('/usr/bin/g++-14 -MD -MT $out -MF $out.d -o $out -c $in',
                     'cd . && ccache /usr/bin/g++-14 -MD -MT $out -MF $out.d -o $out -c $in'):
            self.rule(rule)
            db = build.CompileDb(str(self.build))
            self.assertIsNone(db.cached_command(db.units[0]))
            self.assertIn(os.devnull, build.compile_command(db.units[0], db, '/x'))
        (self.build / 'build.ninja').unlink()
        db = build.CompileDb(str(self.build))
        self.assertIsNone(db.cached_command(db.units[0]))


@unittest.skipUnless(SHOWN, 'no user and mount namespaces here')
class Shown(unittest.TestCase):
    """tools/mutate/shown.py."""

    def setUp(self):
        d = tempfile.TemporaryDirectory()
        self.addCleanup(d.cleanup)
        self.root = Path(d.name)
        (self.root / 'file').write_text('original\n')
        (self.root / 'mutant').write_text('mutant\n')

    def run_shown(self, path, *cmd):
        return subprocess.run(shown.command(str(self.root / path), str(self.root / 'mutant'),
                                            list(cmd)), capture_output=True, text=True)

    def test_the_command_alone_finds_the_mutant_under_every_name_of_the_file(self):
        (self.root / 'link').symlink_to('file')
        p = self.run_shown('file', 'cat', str(self.root / 'file'), str(self.root / 'link'))
        self.assertEqual((p.stdout, p.returncode), ('mutant\nmutant\n', 0), p.stderr)
        self.assertEqual((self.root / 'file').read_text(), 'original\n')
        self.assertNotIn(str(self.root), Path('/proc/self/mountinfo').read_text())

    def test_the_command_is_the_same_user_and_its_status_is_returned(self):
        p = self.run_shown('file', 'sh', '-c', 'id -u; id -g; exit 3')
        self.assertEqual((p.stdout, p.returncode),
                         ('%d\n%d\n' % (os.getuid(), os.getgid()), 3))

    def test_nothing_runs_when_the_mutant_cannot_be_shown(self):
        p = self.run_shown('none', 'echo', 'ran')
        self.assertEqual((p.stdout, p.returncode), ('', shown.NOT_SHOWN))
        self.assertIn('shown.py: ', p.stderr)

    def test_a_compile_that_did_not_get_its_mutant_is_unchecked(self):
        (self.root / 'compile_commands.json').write_text(json.dumps([
            {'directory': str(self.root), 'file': str(self.root / 'a.cpp'), 'output': 'a.o',
             'command': 'true'}]))
        db = build.CompileDb(str(self.root))
        with build.Pool(str(self.root)) as pool:
            verdict = build.Check(str(self.root / 'a.cpp'), b'', db, None, pool,
                                  str(self.root / 'none')).verdict()
        self.assertEqual(verdict[0], 'unchecked')
        self.assertIn('shown.py: ', verdict[1])

    def test_a_machine_that_cannot_is_told_from_one_that_can(self):
        self.assertTrue(shown.works(str(self.root)))
        with patch.object(shown, 'command', side_effect=lambda path, mutant, cmd: cmd):
            self.assertFalse(shown.works(str(self.root)))
        with patch.object(shown, 'command', side_effect=lambda path, mutant, cmd: [
                'sh', '-c', 'cp "$1" "$0"; cat "$0"', path, mutant]):
            self.assertFalse(shown.works(str(self.root)))


if __name__ == '__main__':
    unittest.main()
