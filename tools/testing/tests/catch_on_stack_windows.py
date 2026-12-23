#!/usr/bin/env python3
"""catch_on_stack_windows.py COMPILER FLAGS WORK_DIR: tests the compiler plugin that keeps
caught objects on the stack (cmake/toolchains/catch_on_stack.cpp, decision 0210 item 9), the
toolchain file that builds it, and the guard in vtr/core/panic.hpp for programs without it.

FLAGS are the Windows toolchain's flags as one string. Run by ctest in the windows-clang
preset; programs run on Windows."""
import glob
import os
import shlex
import shutil
import subprocess
import sys
import unittest

ROOT = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', '..'))
TOOLCHAINS = os.path.join(ROOT, 'cmake', 'toolchains')
OFF_STACK = 'the caught object is not on the stack'

# A handler inlined into a coroutine: Clang 20 puts its slot on the coroutine's frame at -O0.
PROGRAM = r'''
#include <coroutine>
#include <exception>
struct task {
  struct promise_type {
    task get_return_object() { return {}; }
    std::suspend_never initial_suspend() noexcept { return {}; }
    std::suspend_never final_suspend() noexcept { return {}; }
    void return_void() {}
    void unhandled_exception() { std::terminate(); }
  };
};
struct fail { int code; };
std::coroutine_handle<> waiter;
struct pause {
  bool await_ready() noexcept { return false; }
  void await_suspend(std::coroutine_handle<> h) noexcept { waiter = h; }
  void await_resume() noexcept {}
};
[[clang::noinline]] void thrower() { throw fail{7}; }
[[clang::always_inline]] inline int guarded() {
  try { thrower(); }
  catch (CAUGHT f) { return f.code; }
  return 0;
}
task run(int* out) {
  co_await pause{};
  *out = guarded();
}
int main() {
  int result = 99;
  run(&result);
  waiter.resume();
  return result == 7 ? 0 : 1;
}
'''

# Programs whose exit status is 42 when a coroutine returns the object it should. Clang 20
# puts that object on the coroutine's frame, which shows when get_return_object is not inlined.
RETURNS = os.path.join(ROOT, 'bug-reports', 'clang', '001-coroutine-return-object-lost')

# A slot marked as a handler's and read in a function with no handler for it.
READ_ELSEWHERE = '''
target triple = "x86_64-pc-windows-msvc"
define i32 @elsewhere() {
  %slot = alloca i32, align 4, !coro.outside.frame !0
  %value = load volatile i32, ptr %slot, align 4
  ret i32 %value
}
!0 = !{}
'''


class CatchOnStack(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        os.makedirs(WORK, exist_ok=True)
        cls.cure = os.path.join(WORK, 'cure.so')
        cls.check_only = os.path.join(WORK, 'check_only.so')
        include = subprocess.run(['/usr/bin/llvm-config-20', '--includedir'], check=True,
                                 capture_output=True, text=True).stdout.strip()
        for plugin, define in ((cls.cure, '-DCURE'),
                               (cls.check_only, '-DCATCH_ON_STACK_CHECK_ONLY')):
            # exceptions-off: a compiler plugin for the host, built as LLVM's libraries are.
            no_exceptions = ['-fno-rtti', '-fno-exceptions']
            subprocess.run([COMPILER, '-std=c++20', '-O1', '-fPIC', '-shared', *no_exceptions,
                            define, '-isystem', include,
                            os.path.join(TOOLCHAINS, 'catch_on_stack.cpp'), '-o', plugin],
                           check=True)

    def compile(self, plugin, source, *flags, out='x.obj'):
        """The compiler's exit status and errors."""
        r = subprocess.run([COMPILER, '--target=x86_64-pc-windows-msvc', *FLAGS, '-std=c++23',
                            '-fpass-plugin=' + plugin, *flags, source,
                            '-o', os.path.join(WORK, out)], capture_output=True, text=True)
        return r.returncode, [line for line in r.stderr.splitlines() if 'error:' in line]

    def write(self, name, text):
        path = os.path.join(WORK, name)
        with open(path, 'w') as f:
            f.write(text)
        return path

    def test_without_the_cure_a_handler_off_the_stack_is_refused_and_named(self):
        source = self.write('program.cpp', PROGRAM)
        for caught in ('const fail&', 'fail'):
            status, errors = self.compile(self.check_only, source, '-O0', '-g', '-gcodeview',
                                          '-c', '-DCAUGHT=' + caught)
            self.assertNotEqual(status, 0)
            self.assertTrue(errors)
            for error in errors:
                self.assertIn(OFF_STACK, error)
                self.assertIn('run(int *)', error)
            self.assertIn('program.cpp:22:', errors[0])  # the try statement

    def test_with_the_cure_the_handler_reads_its_object(self):
        source = self.write('program.cpp', PROGRAM)
        for caught in ('const fail&', 'fail'):
            for level in ('-O0', '-O2'):
                self.assertEqual(self.compile(self.cure, source, level, '-DCAUGHT=' + caught,
                                              '-fuse-ld=lld', out='program.exe'), (0, []))
                ran = subprocess.run([os.path.join(WORK, 'program.exe')], timeout=60)
                self.assertEqual((caught, level, ran.returncode), (caught, level, 0))

    def returned(self, plugin, name, *flags):
        """The exit status of a program of the bug report."""
        self.assertEqual(self.compile(plugin, os.path.join(RETURNS, name), *flags, '-w',
                                      '-fuse-ld=lld', out='returned.exe'), (0, []))
        return subprocess.run([os.path.join(WORK, 'returned.exe')], timeout=60).returncode

    # The optimized builds come first: at -O0 more than the inlining differs.
    def test_with_the_cure_a_coroutine_returns_its_object(self):
        for name in ('example.cpp', 'uninitialized.cpp'):
            for flags in (['-O2', '-fno-inline'], ['-O1', '-fno-inline'], ['-O0'], ['-O2']):
                self.assertEqual((name, flags, self.returned(self.cure, name, *flags)),
                                 (name, flags, 42))

    # When this fails, the compiler no longer has the defect: the mark can go, and the report
    # says in which version.
    def test_without_the_cure_a_coroutine_returns_what_its_freed_frame_holds(self):
        for flags in (['-O0'], ['-O1', '-fno-inline'], ['-O2', '-fno-inline']):
            self.assertEqual((flags, self.returned(self.check_only, 'example.cpp', *flags)),
                             (flags, 0))

    # The defect in library code as it is: async-io's legacy adapters. When they go, or no
    # longer catch in a function a coroutine calls, this case goes with them.
    def test_async_io_legacy_adapters_are_refused_without_the_cure_only(self):
        source = os.path.join(ROOT, 'libraries', 'io', 'async-io', 'tests',
                              'async_io_legacy_test.cpp')
        flags = ['-O2', '-g', '-gcodeview', '-c', '-w', '-DVTR_CATCH_ON_STACK',
                 '-D_ALLOW_KEYWORD_MACROS', '-Dno_unique_address=msvc::no_unique_address',
                 '-I' + os.path.join(ROOT, 'tools', 'testing', 'include')]
        flags += ['-I' + d for d in glob.glob(os.path.join(ROOT, 'libraries', '*', '*', 'include'))]
        status, errors = self.compile(self.check_only, source, *flags)
        self.assertNotEqual(status, 0)
        self.assertTrue(errors)
        for error in errors:
            self.assertIn(OFF_STACK, error)
            self.assertIn('legacy.hpp', error)
        self.assertEqual(self.compile(self.cure, source, *flags), (0, []))

    def test_a_slot_used_where_its_handler_is_not_is_refused(self):
        source = self.write('elsewhere.ll', READ_ELSEWHERE)
        status, errors = self.compile(self.cure, source, '-O0', '-c')
        self.assertNotEqual(status, 0)
        self.assertEqual(len(errors), 1)
        self.assertIn('a caught object is used after a suspension in elsewhere', errors[0])

    def configure(self, plugin_source):
        """Configures an empty project with a copy of the toolchain file beside this plugin
        source: the exit status and the output."""
        project = os.path.join(WORK, 'project')
        shutil.rmtree(project, ignore_errors=True)
        os.makedirs(project)
        shutil.copy(os.path.join(TOOLCHAINS, 'windows-x86_64.cmake'), project)
        with open(os.path.join(project, 'catch_on_stack.cpp'), 'w') as f:
            f.write(plugin_source)
        with open(os.path.join(project, 'CMakeLists.txt'), 'w') as f:
            f.write('cmake_minimum_required(VERSION 3.28)\nproject(p LANGUAGES CXX)\n')
        r = subprocess.run(['cmake', '-S', project, '-B', os.path.join(project, 'b'), '-G', 'Ninja',
                            '-DCMAKE_TOOLCHAIN_FILE=' +
                            os.path.join(project, 'windows-x86_64.cmake')],
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        return r.returncode, ' '.join(r.stdout.split())

    def test_a_plugin_that_does_not_build_or_load_fails_the_configure(self):
        status, text = self.configure('#error "broken"\n')
        self.assertNotEqual(status, 0)
        self.assertIn('catch_on_stack.cpp does not build', text)
        self.assertNotIn('unable to load plugin', text)  # it stopped there
        status, text = self.configure('int not_a_plugin;\n')
        self.assertNotEqual(status, 0)
        self.assertIn('unable to load plugin', text)

    def test_panic_hpp_refuses_an_affected_clang_that_has_no_cure(self):
        source = self.write('guard.cpp', '#include <vtr/core/panic.hpp>\n')
        include = '-I' + os.path.join(ROOT, 'libraries', 'core', 'core', 'include')

        def version(major, minor, patch):
            return ['-Wno-builtin-macro-redefined', '-D__clang_major__=%d' % major,
                    '-D__clang_minor__=%d' % minor, '-D__clang_patchlevel__=%d' % patch]
        for flags, refused in (([], True), (['-DVTR_CATCH_ON_STACK'], False),
                               (version(23, 1, 8), True)):
            status, errors = self.compile(self.cure, source, '-fsyntax-only', include, *flags)
            self.assertEqual((flags, status != 0), (flags, refused))
            self.assertEqual((flags, any('Clang can miscompile coroutines' in e for e in errors)),
                             (flags, refused))


if __name__ == '__main__':
    COMPILER, FLAGS, WORK = sys.argv[1:4]
    FLAGS = shlex.split(FLAGS)
    unittest.main(argv=sys.argv[:1] + sys.argv[4:])
