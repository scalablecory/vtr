"""Tests of tools/symbolize/symbolize.py on a program the test links with a build id and
debug lines: frames named with function, file and line, moved from the image line's load
address, a build id that is not the ELF's refused, --expect and a command's status."""
import importlib.util
import io
import os
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
from contextlib import redirect_stderr, redirect_stdout

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SPEC = importlib.util.spec_from_file_location(
    'symbolize', os.path.join(ROOT, 'tools', 'symbolize', 'symbolize.py'))
symbolize = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(symbolize)
GXX = '/usr/bin/g++-14'
# fail never returns, so route's call of it is route's last instruction: its return
# address is the first byte of what follows, and only a lookup one byte back names route.
SOURCE = ('extern "C" __attribute__((noinline, noreturn)) void fail() {\n'  # line 1
          '  for (;;) asm volatile("");\n'
          '}\n'
          '__attribute__((noinline)) void route(int x) {\n'  # line 4
          '  if (x) fail();\n'  # line 5: the call
          '  asm volatile("");\n'
          '}\n'
          # A coroutine's await, as a task's awaiter is inlined into the coroutine's code:
          '__attribute__((always_inline)) inline void hand_over() { fail(); }\n'  # line 8
          '__attribute__((noinline)) void waits() {\n'  # line 9
          '  hand_over();\n'  # line 10: the await
          '}\n'
          'extern "C" int _start() { route(1); waits(); return 0; }\n')


class Paths(unittest.TestCase):
    def test_a_file_is_named_from_the_root_whichever_checkout_compiled_it(self):
        with tempfile.TemporaryDirectory() as directory:
            root = os.path.join(directory, 'here')
            for at in ('hal/x', '.claude/worktrees/one/hal/x'):
                os.makedirs(os.path.join(root, at))
                with open(os.path.join(root, at, 'a.cpp'), 'w', encoding='utf-8'):
                    pass
            for path in (root + '/hal/x/a.cpp', root + '/build/../hal/x/a.cpp',
                         root + '/.claude/worktrees/one/hal/x/a.cpp',
                         '/gone/elsewhere/hal/x/a.cpp'):
                self.assertEqual(symbolize.shorten(path, root), 'hal/x/a.cpp')
            for path in ('/usr/include/c++/14/vector', '/gone/hal/x/b.cpp', '/gone/a.cpp'):
                self.assertEqual(symbolize.shorten(path, root), path)


class Offline(unittest.TestCase):
    def test_the_symbolizer_gets_no_debuginfod_server(self):
        seen = {}

        def run(command, **kwargs):
            seen['env'] = kwargs.get('env')
            return subprocess.CompletedProcess(command, 0, '', '')

        saved_run, saved_env = symbolize.subprocess.run, os.environ.get('DEBUGINFOD_URLS')
        os.environ['DEBUGINFOD_URLS'] = 'https://debuginfod.example.invalid'
        symbolize.subprocess.run = run
        try:
            symbolize.lookup('x.elf', [0x1000])
        finally:
            symbolize.subprocess.run = saved_run
            if saved_env is None:
                del os.environ['DEBUGINFOD_URLS']
            else:
                os.environ['DEBUGINFOD_URLS'] = saved_env
        self.assertIsNotNone(seen['env'])
        self.assertNotIn('DEBUGINFOD_URLS', seen['env'])
        self.assertEqual(seen['env'].get('PATH'), os.environ.get('PATH'))


@unittest.skipUnless(os.path.exists(GXX) and os.path.exists(symbolize.SYMBOLIZER),
                     'needs g++-14 and llvm-symbolizer-20')
class Symbolize(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.mkdtemp()
        source = os.path.join(self.dir, 'x.cpp')
        with open(source, 'w') as f:
            f.write(SOURCE)
        self.elf = os.path.join(self.dir, 'x.elf')
        # exceptions-off: a -nostdlib fixture ELF that links no runtime to throw with
        subprocess.run([GXX, '-O1', '-g', '-nostdlib', '-static', '-fno-exceptions', source,
                        '-o', self.elf, '-Wl,--build-id=sha1',
                        '-Wl,--defsym=__image_start=0x400100'], check=True)
        with open(self.elf, 'rb') as f:
            self.build_id, self.start = symbolize.elf_facts(f.read())
        nm = subprocess.run(['/usr/bin/llvm-nm-20', self.elf], capture_output=True, text=True,
                            check=True).stdout
        self.route = next(int(line.split()[0], 16) for line in nm.splitlines()
                          if line.endswith(' _Z5routei'))
        # The return address of route's call of fail: the instruction after the call.
        dis = subprocess.run(['/usr/bin/llvm-objdump-20', '-d', '--no-show-raw-insn', self.elf],
                             capture_output=True, text=True, check=True).stdout.splitlines()
        call = next(i for i, line in enumerate(dis) if 'call' in line and '<fail>' in line)
        after = next(re.match(r'\s*([0-9a-f]+):', line) for line in dis[call + 1:]
                     if re.match(r'\s*[0-9a-f]+:', line))
        self.returns = int(after.group(1), 16)
        # The call in waits, inside hand_over inlined there: a site, as a task's await records
        # it, is given one byte back, inside the call.
        start = next(i for i, line in enumerate(dis) if line.endswith('<_Z5waitsv>:'))
        self.site = next(int(re.match(r'\s*([0-9a-f]+):', line).group(1), 16)
                         for line in dis[start:] if 'call' in line and '<fail>' in line)

    def tearDown(self):
        shutil.rmtree(self.dir)

    def run_tool(self, args, stdin=''):
        out, err = io.StringIO(), io.StringIO()
        old = sys.stdin
        sys.stdin = io.StringIO(stdin)
        try:
            with redirect_stdout(out), redirect_stderr(err):
                status = symbolize.main(['symbolize.py'] + args)
        finally:
            sys.stdin = old
        return status, out.getvalue(), err.getvalue()

    def test_the_elf_facts(self):
        self.assertRegex(self.build_id, r'^[0-9a-f]{40}$')
        self.assertEqual(self.start, 0x400100)  # __image_start, not the first loaded byte

    def test_a_frame_is_named_with_its_line_moved_from_the_load_address(self):
        base = 0x7f0000000
        log = ('vtr panic: x\nimage: build %s at 0x%x\ntrace:\n'
               '[ 1.00]   #0 0x%x\n' % (self.build_id, base, self.returns - 0x400100 + base))
        status, out, _ = self.run_tool([self.elf], log)
        self.assertEqual(status, 0)
        self.assertRegex(out, r'#0 0x[0-9a-f]+    route\(int\) at .*x\.cpp:5\n')
        self.assertTrue(out.startswith('vtr panic: x\n'))

    def test_without_an_image_line_the_addresses_are_the_elfs(self):
        status, out, _ = self.run_tool([self.elf], '  #3 0x%x fail()+0x4\n' % self.returns)
        self.assertEqual(status, 0)
        self.assertRegex(out, r'#3 0x[0-9a-f]+ fail\(\)\+0x4    route\(int\) at .*x\.cpp:5')

    def test_an_error_pages_marked_frames_are_named_too(self):
        # The application's, as web's error_page.cpp writes them: a return address with its
        # place and source line, and a coroutine's start. The saved page has the text once
        # more, with addresses, behind the layout, which has none.
        text = ('calls, the latest first (*: the application\'s own code):\n'
                '  #1 * 0x%x route(int) at x.cpp:5\n'
                '       fail();\n'
                'its coroutines, the running one first, each awaited by the next:\n'
                '  #9 * 0x%x route(int), which begins at x.cpp:4 (awaited)\n'
                % (self.returns, self.route))
        saved = ('<div class="app"><b>route(int)</b> at <b>x.cpp:5</b><code>fail();</code></div>\n'
                 '<details class="raw"><summary>All of it as text</summary><pre>' + text +
                 '</pre></details></body></html>\n')
        for page in (text, saved):
            status, out, _ = self.run_tool([self.elf], page)
            self.assertEqual(status, 0)
            self.assertEqual(out.count('\n'), page.count('\n'))
            self.assertRegex(out, r'(?m)^  #1 .* at x\.cpp:5    route\(int\) at .*x\.cpp:5$')
            self.assertRegex(out, r'(?m)^  #9 .*\(awaited\)    route\(int\) at .*x\.cpp:4$')

    def test_an_awaited_frame_is_named_at_its_functions_start(self):
        # One byte before route's start is fail's (or nothing's): only a lookup at the
        # address itself names route.
        status, out, _ = self.run_tool([self.elf], '  #4 0x%x (awaited)\n' % self.route)
        self.assertEqual(status, 0)
        self.assertRegex(out, r'#4 0x[0-9a-f]+ \(awaited\)    route\(int\) at .*x\.cpp:4')

    def test_an_awaited_site_is_named_by_the_coroutine_that_waits_there(self):
        # The address is inside hand_over, inlined into waits: the awaited line names waits at
        # the line of the await, not the inlined call. A plain frame there keeps the chain.
        log = '  #4 0x%x (awaited)\n  #5 0x%x\n' % (self.site, self.site + 1)
        status, out, _ = self.run_tool([self.elf], log)
        self.assertEqual(status, 0)
        self.assertRegex(out, r'(?m)^  #4 0x[0-9a-f]+ \(awaited\)    waits\(\) at .*x\.cpp:10$')
        self.assertRegex(out, r'(?m)^  #5 0x[0-9a-f]+    hand_over\(\) at .*x\.cpp:8; '
                              r'inlined into waits\(\) at .*x\.cpp:10$')

    def test_interrupted_code_is_named_at_the_instruction_itself(self):
        # The first instruction of route: one byte back is another function's.
        status, out, _ = self.run_tool([self.elf], '  #4 0x%x (interrupted)\n' % self.route)
        self.assertEqual(status, 0)
        self.assertRegex(out, r'#4 0x[0-9a-f]+ \(interrupted\)    route\(int\) at .*x\.cpp:4')

    def test_a_frame_in_another_file_stays_as_it_is(self):
        # Its address may well be one of this ELF's functions, when that has no image line.
        line = '  #5 0x%x (libc.so.6+0x2a1ca)\n' % self.returns
        status, out, _ = self.run_tool([self.elf], line)
        self.assertEqual(status, 0)
        self.assertEqual(out, line)

    def test_an_address_outside_every_function_is_unknown(self):
        status, out, _ = self.run_tool([self.elf], '  #0 0x10\n')
        self.assertEqual(status, 0)
        self.assertIn('#0 0x10    ??', out)

    def test_an_address_before_the_image_is_unknown_and_the_others_are_named(self):
        # An image's walk can end in a frame at 0; the image starts at `base`.
        base = 0x7f0000000
        log = ('image: build %s at 0x%x\n  #0 0x%x\n  #1 0x0\n  #2 0x%x\n  #3 0x%x (awaited)\n'
               % (self.build_id, base, self.returns - 0x400100 + base, base, base - 1))
        status, out, err = self.run_tool([self.elf], log)
        self.assertEqual((status, err), (0, ''))
        self.assertRegex(out, r'#0 0x[0-9a-f]+    route\(int\) at ')
        self.assertIn('#1 0x0    ??\n', out)
        self.assertRegex(out, r'#2 0x7f0000000    \?\?\n')  # its call is before the image
        self.assertRegex(out, r'#3 0x[0-9a-f]+ \(awaited\)    \?\?\n')

    def test_a_number_that_is_no_address_is_unknown(self):
        status, out, err = self.run_tool([self.elf], '  #0 0x1%s\n' % ('0' * 16 + '1'))
        self.assertEqual((status, err), (0, ''))
        self.assertTrue(out.endswith('    ??\n'), out)

    def test_another_builds_id_is_refused(self):
        other = ('0' if self.build_id[0] != '0' else '1') + self.build_id[1:]
        log = 'image: build %s at 0x1000\n  #0 0x%x\n' % (other, self.returns)
        status, _, err = self.run_tool([self.elf], log)
        self.assertEqual(status, 2)
        self.assertIn('build id', err)

    def test_expect_fails_when_no_line_matches(self):
        log = '  #0 0x%x\n' % self.returns
        self.assertEqual(self.run_tool([self.elf, '--expect', r'route\(int\) at'], log)[0], 0)
        status, _, err = self.run_tool([self.elf, '--expect', r'fail\(\) at'], log)
        self.assertEqual(status, 1)
        self.assertIn("no line matches", err)

    def test_a_log_file_is_read(self):
        path = os.path.join(self.dir, 'serial.log')
        with open(path, 'w') as f:
            f.write('  #0 0x%x\n' % self.returns)
        status, out, _ = self.run_tool([self.elf, path])
        self.assertEqual(status, 0)
        self.assertIn('route(int) at', out)

    def test_a_command_is_run_and_its_failure_kept(self):
        line = '  #0 0x%x' % self.returns
        status, out, _ = self.run_tool([self.elf, '--', sys.executable, '-c',
                                        'print(%r)' % line])
        self.assertEqual(status, 0)
        self.assertIn('route(int) at', out)
        status, out, err = self.run_tool([self.elf, '--', sys.executable, '-c',
                                          'print(%r); raise SystemExit(3)' % line])
        self.assertEqual(status, 1)
        self.assertIn('route(int) at', out)
        self.assertIn('exited 3', err)

    def test_not_an_elf(self):
        path = os.path.join(self.dir, 'not.elf')
        with open(path, 'wb') as f:
            f.write(b'MZ' + bytes(64))
        self.assertEqual(self.run_tool([path], '  #0 0x10\n')[0], 2)


if __name__ == '__main__':
    unittest.main()
