"""tools/header_users.py: what a changed public header newly brings, whether the sources of other
components still compile with it, and which tests of theirs a gate does not run. In a repository of
the test's own, with the compiler. Mutations: header_users_mutations.json."""
import contextlib
import io
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import header_users  # noqa: E402

A, B = 'libraries/net/a', 'libraries/net/b'
HEADER = A + '/include/vtr/a/a.hpp'
BEFORE = '#pragma once\n#include <vtr/b/b.hpp>\nnamespace vtr::a {\nint f();\n}\n'
AFTER = BEFORE.replace('b.hpp>\n', 'b.hpp>\n#include <vtr/b/middle.hpp>\n')
USER = '#include <vtr/a/a.hpp>\nusing namespace vtr;\n' \
       'namespace {\nstruct secrets { int x; };\n}\n' \
       'int g() {\n  secrets a{1};\n  return a.x;\n}\n'


class Users(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = folder.name
        for path, text in (
                (HEADER, BEFORE),
                (B + '/include/vtr/b/b.hpp', '#pragma once\nnamespace vtr::b {}\n'),
                (B + '/include/vtr/b/middle.hpp', '#pragma once\n#include "deep.hpp"\n'),
                (B + '/include/vtr/b/deep.hpp', '#pragma once\nnamespace vtr::secrets {}\n'
                                                'namespace vtr::secrets::detail {}\n'
                                                '// namespace vtr::told {\n'),
                ('examples/bad/bad.cpp', USER),
                ('examples/good/good.cpp', '#include <vtr/a/a.hpp>\nint h() { return 1; }\n'),
                (A + '/tests/a_test.cpp', USER)):
            self.write(path, text)
        self.git('init', '-q', '-b', 'main')
        self.git('add', '-A')
        self.git('commit', '-q', '-m', 'base')
        self.git('checkout', '-q', '-b', 'work')

    def write(self, path, text):
        path = Path(self.root, path)
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text)

    def git(self, *args):
        subprocess.run(['git', '-c', 'user.name=t', '-c', 'user.email=t@t', *args],
                       cwd=self.root, capture_output=True, text=True, check=True)

    def brought(self, *changed):
        return header_users.brought([HEADER], changed, self.root)

    def test_what_a_header_newly_brings_through_others_is_named(self):
        self.assertEqual(self.brought(), {})
        self.write(HEADER, AFTER)
        self.assertEqual(self.brought(HEADER), {
            (('vtr/b/deep.hpp', 'vtr/b/middle.hpp'), ('vtr::secrets',)): [HEADER]})

    def test_a_namespace_that_the_header_itself_opens_is_new_too(self):
        self.write(HEADER, BEFORE + 'inline namespace vtr::c::d {\n}\n')
        self.assertEqual(self.brought(HEADER), {((), ('vtr::c', 'vtr::c::d')): [HEADER]})

    def test_only_a_header_of_main_with_other_code_counts(self):
        new = A + '/include/vtr/a/new.hpp'
        self.write(new, '#pragma once\n')
        self.write(HEADER, '// What it is.\n\n' + BEFORE)
        changed = {HEADER, new, A + '/src/a.cpp', B + '/include/vtr/b/b.hpp'}
        self.assertEqual(header_users.of([A], changed, self.root), [])
        self.write(HEADER, AFTER)
        self.assertEqual(header_users.of([A], changed, self.root), [HEADER])
        self.assertEqual(header_users.of([B], changed, self.root), [])
        os.remove(Path(self.root, HEADER))
        self.assertEqual(header_users.of([A], changed, self.root), [])

    def test_who_a_new_namespace_can_harm(self):
        for text, harmed in ((USER, True), (USER.replace('secrets', 'secrets_2'), False),
                             (USER.replace('using namespace vtr;', ''), False),
                             (USER.replace('namespace vtr;', 'namespace vtr::net;'), False)):
            self.assertEqual(header_users.in_danger(text, {'vtr::secrets'}), harmed, text)

    def compiled(self, *sources, names=('vtr::secrets',), limit=60, gaps=()):
        """(status, output) of `compiled` when these are the header's users."""
        flags = ' '.join('-I%s/%s/include' % (self.root, d) for d in (A, B))
        units = [(s, {'directory': self.root, 'file': s,
                      'command': '/usr/bin/g++-14 -std=c++23 %s -o x.o -c %s' % (flags, s)})
                 for s in sources]
        with patch.object(header_users, 'users', return_value=(units, list(gaps))), \
                contextlib.redirect_stdout(io.StringIO()) as out, \
                contextlib.redirect_stderr(out):
            status = header_users.compiled([HEADER], [A], set(names), 1, limit, self.root)
        return status, out.getvalue()

    def test_a_source_of_another_component_that_no_longer_compiles_fails(self):
        both = ('examples/bad/bad.cpp', 'examples/good/good.cpp')
        self.assertEqual(self.compiled(*both)[0], 0)
        self.write(HEADER, AFTER)
        status, out = self.compiled(*both, gaps=['one is not known'])
        self.assertEqual(status, 1, out)
        self.assertRegex(out, r"(?m)^examples/bad/bad.cpp:7: reference to .secrets. is ambiguous "
                              r'\(1: examples/bad/bad.cpp\)$')
        self.assertNotIn('bad.cpp:8:', out)  # which follows from it
        self.assertIn('2 checked, 1 with an error', out)
        self.assertIn('of these sources 1 say `using namespace` and use a new name', out)
        self.assertIn('[INCOMPLETE] one is not known', out)

    def test_those_in_danger_come_first_and_what_the_limit_cuts_is_counted_with_a_command(self):
        with patch.object(header_users.sweep, 'run_all', side_effect=lambda jobs, *_: [
                (jobs[0][0], 0, ''), *((j[0], None, '') for j in jobs[1:])]) as run:
            status, out = self.compiled('examples/a.cpp', 'examples/bad/bad.cpp')
        self.assertEqual([j[0] for j in run.call_args.args[0]],
                         ['examples/bad/bad.cpp', 'examples/a.cpp'])
        self.assertEqual(status, 0)  # what was not looked at is no failure
        self.assertIn('[note] users: 1 of 2 sources that include %s were NOT compiled' % HEADER,
                      out)
        self.assertIn('all of them: tools/sweep.py %s -p linux-gcc --limit 1800\n' % HEADER, out)

    def test_nobody_uses_it(self):
        self.assertIn('[note] users: no source of another component on linux-gcc includes',
                      self.compiled()[1])

    def takes(self, count, configured=True):
        self.write(HEADER, AFTER)
        if configured:
            self.write('build/linux-gcc/build.ninja', '')
        with patch.object(header_users, 'users', return_value=([0] * count, [])), \
                patch.object(header_users.processors, 'build_jobs', return_value=5):
            return header_users.takes([A], {HEADER}, self.root)

    def test_the_time_is_that_of_its_users_up_to_the_limit(self):
        tests, limit = header_users.TESTS, header_users.LIMIT
        self.assertEqual(self.takes(0, False), (tests / 2 + limit / 2, tests + limit,
                                                tests * 2 + limit))
        self.assertEqual(self.takes(20)[1], tests + 10)
        self.assertEqual(self.takes(9000)[2], tests * 2 + limit)
        with patch.object(header_users, 'users') as asked:
            self.assertEqual(header_users.takes([A], {A + '/src/a.cpp'}, self.root)[1], tests)
        asked.assert_not_called()

    def run_main(self, status=0, headers=(HEADER,), changed=(HEADER,), found=(), unknown=()):
        with patch.object(header_users.gate, 'gated_dirs', side_effect=lambda names: {
                n: A if n == 'a' else None for n in names}), \
                patch.object(header_users.gate, 'changed_since_main', return_value=changed), \
                patch.object(header_users, 'of', return_value=list(headers)), \
                patch.object(header_users, 'brought', return_value={
                    (('vtr/b/b.hpp',), ('vtr::secrets',)): [HEADER]}), \
                patch.object(header_users, 'compiled', return_value=status) as compiled, \
                patch.object(header_users.component_users, 'of', return_value=(
                    list(found), list(unknown))), \
                contextlib.redirect_stdout(io.StringIO()) as out:
            got = header_users.main(['a'])
        self.compiled_with = compiled.call_args and compiled.call_args.args
        return got, out.getvalue()

    def test_it_says_what_is_new_and_names_the_tests_that_did_not_run(self):
        tests = ['t%d_test' % i for i in range(6)]
        status, out = self.run_main(found=[('kvm-x86_64', ['one_qemu'], 1),
                                           ('windows-clang', tests, 9)],
                                    unknown=[('qemu-riscv32', 'why')])
        self.assertEqual(status, 0)
        self.assertEqual(self.compiled_with[2], {'vtr::secrets'})
        self.assertEqual(out.splitlines(), [
            '[note] users: %s newly brings namespace vtr::secrets and includes vtr/b/b.hpp: a '
            'program that says `using namespace vtr;` has that name now' % HEADER,
            '[note] users: which tests of qemu-riscv32 have a is not known: why',
            '[note] users: not run, on kvm-x86_64: one_qemu',
            '[note] users: not run, on windows-clang: t0_test, t1_test, t2_test, t3_test and 2 '
            'more (one of each program; 9 have a)',
            '[note] users: not run, the tests of other libraries that use a: tools/check.py test '
            '--dependents a -p linux-gcc; the commands of those above: tools/check.py list '
            '--users a'])

    def test_a_failure_is_the_last_thing_said(self):
        status, out = self.run_main(1, found=[('kvm-x86_64', ['one_qemu'], 1)])
        self.assertEqual((status, 'not run' in out), (1, False))

    def test_without_a_changed_header_nothing_is_compiled(self):
        status, out = self.run_main(headers=())
        self.assertEqual((status, self.compiled_with), (0, None))
        self.assertIn('no public header that main has changed', out)

    def test_when_git_cannot_tell_it_is_no_pass(self):
        self.assertEqual(self.run_main(changed=None)[0], 2)


if __name__ == '__main__':
    unittest.main()
