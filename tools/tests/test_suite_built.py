"""benchmarks/suite/built.py refuses a server that was not built from the sources that are there,
as a mutation run leaves one behind. A fixture tree only. Mutations:
tools/tests/suite_built_mutations.json."""
import contextlib
import importlib.util
import io
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tarfile
import tempfile
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'benchmarks/suite'))
import beside  # noqa: E402

_spec = importlib.util.spec_from_file_location('built_subject', ROOT / 'benchmarks/suite/built.py')
built = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(built)


_spec = importlib.util.spec_from_file_location('build_subject',
                                               ROOT / 'benchmarks/suite/servers/build.py')
build = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(build)


class OnWindows(unittest.TestCase):
    """Without Windows: a folder stands for the one there, and its compiler writes one file."""

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.every = Path(tmp.name) / 'vtr-suite'
        self.builds = []
        for name, stand_in in (('windows_folder', lambda _: tmp.name), ('path', str),
                               ('on_windows', self.compile)):
            patch = mock.patch.object(build, name, stand_in)
            patch.start()
            self.addCleanup(patch.stop)

    def compile(self, _command, program, _more):
        build.built.forget(program)
        Path(program).parent.mkdir(parents=True, exist_ok=True)
        Path(program).write_text('a program')
        self.builds.append(program)

    def test_what_may_be_running_is_built_when_it_is_missing_or_old_alone(self):
        program = build.beside()
        self.assertEqual((build.beside(), self.builds), (program, [program]))
        with mock.patch.object(build.built, 'sources', lambda *_: 'changed'):
            build.beside()
            build.beside()
        self.assertEqual(len(self.builds), 2)
        build.beside()
        Path(program).unlink()
        build.beside()
        self.assertEqual(len(self.builds), 4)

    def test_each_checkout_has_its_own_folder_and_its_own_beside(self):
        ours = build.beside()
        with mock.patch.object(build, 'HERE', str(self.every)):  # another, which is there
            theirs = build.beside()
            self.assertNotEqual(ours, theirs)
        self.assertEqual(build.beside(), ours)
        self.assertEqual(self.builds, [ours, theirs])
        server = Path(theirs).parents[4] / 'tokio/release/shop.exe'
        self.assertEqual(beside.starter(str(server)), theirs)

    def test_the_folder_of_a_checkout_that_is_gone_goes(self):
        with mock.patch.object(build, 'HERE', str(self.every / 'gone')):
            gone = Path(build.beside())
        crates = self.every / 'cargo/crate'
        crates.parent.mkdir()
        crates.write_text('for all')
        ours = Path(build.beside())
        self.assertEqual((gone.exists(), gone.parents[4].exists()), (False, False))
        self.assertTrue(ours.exists() and crates.exists())

    def crate(self, name, *files):
        """A package that cargo fetched and unpacked, at the time 100."""
        cache, src = (self.every / 'cargo/registry' / which / 'index' for which in
                      ('cache', 'src'))
        cache.mkdir(parents=True, exist_ok=True)
        for file in files:
            (src / name / file).parent.mkdir(parents=True, exist_ok=True)
            (src / name / file).write_text(file)
        with tarfile.open(cache / (name + '.crate'), 'w:gz') as archive:
            archive.add(src / name, name)
        (src / name / '.cargo-ok').write_text('')  # cargo's own, in no archive
        for folder in (src / name, *(src / name).rglob('*')):
            os.utime(folder, (100, 100))
        return src / name

    def made(self, checkout, name, when, file='out/lib'):
        """What a build script left at that time."""
        folder = self.every / checkout / 'tokio/release/build' / name
        its = self.every / checkout / 'tokio/release/.fingerprint' / name
        (folder / file).parent.mkdir(parents=True)
        (folder / file).write_text('made')
        its.mkdir(parents=True)
        for each in (folder, its):
            os.utime(each, (when, when))
        return folder, its

    def mend(self):
        with contextlib.redirect_stderr(io.StringIO()) as said:
            build.mend(str(self.every))
        return said.getvalue()

    def test_a_package_that_lost_files_is_unpacked_again_with_what_was_made_from_the_rest(self):
        whole = self.crate('quinn-0.11.12', 'src/lib.rs')
        aws = self.crate('aws-lc-sys-0.48.0', 'src/lib.rs', 'builder/nasm/sha.obj')
        old, late = '-' + '0' * 16, '-' + 'f' * 16
        good = self.made('one', 'aws-lc-sys' + old, 150)
        bad = self.made('one', 'aws-lc-sys' + late, 250) + self.made(
            'two', 'aws-lc-sys' + late, 260)
        others = self.made('one', 'quinn' + late, 250) + self.made(
            'one', 'aws-lc-sys-more' + late, 250) + self.made(
                'three', 'aws-lc-sys' + late, 250, 'output')
        self.assertEqual(self.mend(), '')  # all is there
        self.assertTrue(all(each.exists() for each in (aws, *bad)))
        (aws / 'builder/nasm/sha.obj').unlink()
        os.utime(aws / 'builder/nasm', (200, 200))
        self.assertEqual(self.mend(), 'build: files were gone from 1 packages, which are unpacked '
                         'again. Built anew: aws-lc-sys\n')
        self.assertFalse(any(each.exists() for each in (aws, *bad)))
        self.assertTrue(all(each.exists() for each in (whole, *good, *others)))
        self.assertTrue((aws.parents[2] / 'cache/index/aws-lc-sys-0.48.0.crate').exists())

    def test_a_package_that_lost_a_folder_or_its_archive_is_no_whole_one(self):
        first = self.crate('ring-0.17.14', 'src/lib.rs', 'pregenerated/a.obj')
        ran = self.made('one', 'ring-' + '1' * 16, 250)
        shutil.rmtree(first / 'pregenerated')
        os.utime(first, (200, 200))
        second = self.crate('cc-1.16.0', 'src/lib.rs')
        its = self.made('one', 'cc-' + '1' * 16, 50)
        (second.parents[2] / 'cache/index/cc-1.16.0.crate').unlink()
        self.assertIn('from 2 packages, which are unpacked again. Built anew: cc, ring\n',
                      self.mend())
        self.assertFalse(any(each.exists() for each in (first, second, *ran, *its)))

    def test_the_packages_are_looked_at_before_rust_builds(self):
        (self.every.parent / '.rustup/toolchains/nightly-x86_64-pc-windows-msvc/bin').mkdir(
            parents=True)
        package = self.crate('ring-0.17.14', 'src/lib.rs')
        (package / 'src/lib.rs').unlink()
        with contextlib.redirect_stderr(io.StringIO()):
            program = build.tokio_windows()
        self.assertFalse(package.exists())
        self.assertEqual(self.builds[-1], program)

    def test_a_program_of_windows_is_told_with_its_compiler_and_that_linux_has_another(self):
        rust = self.every.parent / 'rustc.exe'
        other = ', while the program for Linux is compiled by ' + built.installed.RUST
        for version, commit, says in (
                ('1.96.0-nightly (ac7f 2026-03-20)', 'ac7f', 'version 1.96.0-nightly (ac7f '
                                                             '2026-03-20)' + other),
                (built.installed.RUST + ' (4fe8 2026-12-22)', '4fe8',
                 'version ' + built.installed.RUST + ' (4fe8 2026-12-22)'),
                # Another one is installed by now.
                (built.installed.RUST + ' (4fe8 2026-12-22)', 'ac7f',
                 'of the commit ac7f00000' + other)):
            rust.write_text("#!/bin/sh\necho 'rustc %s'\n" % version)
            rust.chmod(0o700)
            self.assertEqual(built.of_commit(commit + '0' * 36, str(rust)), 'rustc ' + says)
        program = self.every.parent / 'shop.exe'
        program.write_bytes(b'MZ\0/rustc/%s/library\\alloc\0/rustc/%s/library' % ((b'c' * 40,) * 2))
        with mock.patch.object(built, 'of_commit', lambda commit: 'of ' + commit):
            self.assertEqual(built.compilers(str(program)), ['of ' + 'c' * 40])

    def test_a_program_without_its_own_runtime_is_told_with_the_one_that_it_takes(self):
        there = self.every.parent / 'shared/Microsoft.NETCore.App'
        for version in ('8.0.34', '10.0.9', '10.0.16', '10.1.20', '10.0.17-rc.1'):
            (there / version).mkdir(parents=True)
        self.assertEqual(built.taken('Microsoft.NETCore.App', '10.0.0', str(there.parent)),
                         'Microsoft.NETCore.App 10.0.16')
        self.assertEqual(built.taken('Other', '10.0.0', str(there.parent)),
                         'Other 10.0.0 or a later patch')
        config = self.every.parent / 'shop.runtimeconfig.json'
        with mock.patch.object(built, 'taken', lambda name, least: '%s from %s' % (name, least)):
            for part, says in (('frameworks', 'A from 10.0.0'), ('includedFrameworks', 'A 10.0.0')):
                config.write_text(json.dumps(
                    {'runtimeOptions': {part: [{'name': 'A', 'version': '10.0.0'}]}}))
                self.assertEqual(built.compilers(str(config.with_name('shop.exe'))), [says])


# It names the SDKs that ../sdks has, and notes how it was asked to publish. Where it writes the
# program and what it says of the runtime is what the SDK of Windows did; none of Linux was tried.
DOTNET = '''#!%s
import json, os, sys
base = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
if sys.argv[1:] == ['--list-sdks']:
    print(open(base + '/sdks').read(), end='')
    sys.exit(0)
with open(base + '/asked', 'w') as out:
    json.dump([sys.argv[1:], dict(os.environ), sorted(os.sched_getaffinity(0))], out)
if os.path.exists(base + '/fails'):
    sys.exit(1)
name = os.path.basename(sys.argv[2])[:-len('.csproj')]
folder = '%%s/out/%%s/publish/%%s/release_linux-x64/' %% (
    base, os.path.basename(os.path.dirname(sys.argv[2])), name)
os.makedirs(folder, exist_ok=True)
with open(folder + name, 'w') as out:
    out.write('a program')
with open(folder + name + '.runtimeconfig.json', 'w') as out:
    json.dump({'runtimeOptions': {'includedFrameworks': [
        {'name': 'Microsoft.NETCore.App', 'version': '10.0.99'}]}}, out)
''' % sys.executable


class WithTheSdkOfThisSystem(unittest.TestCase):
    """No program of Windows is on the PATH, and a `dotnet` that is made up stands there."""

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.base = Path(tmp.name)
        for name in ('bin', 'bench/debs/usr/lib/x86_64-linux-gnu', 'other'):
            (self.base / name).mkdir(parents=True)
        self.quic = self.base / 'bench/debs/usr/lib/x86_64-linux-gnu/libmsquic.so.2'
        (self.quic.parent / 'libmsquic.so.2.6.0').write_text('MsQuic')
        self.quic.symlink_to('libmsquic.so.2.6.0')
        self.dotnet = self.base / 'bin/dotnet'
        self.dotnet.write_text(DOTNET)
        self.dotnet.chmod(0o755)
        self.sdks('8.0.404', '10.0.302')
        for tool in ('nice', 'taskset'):
            (self.base / 'other' / tool).symlink_to(shutil.which(tool))
        self.patch(mock.patch.dict(os.environ, {
            'PATH': '%s:%s' % (self.base / 'bin', self.base / 'other'),
            'VTR_BENCH': str(self.base / 'bench')}))
        self.patch(mock.patch.object(build, 'OUT', str(self.base / 'out')))

    def patch(self, its):
        its.start()
        self.addCleanup(its.stop)

    def sdks(self, *versions):
        (self.base / 'sdks').write_text(''.join(
            '%s [/usr/lib/dotnet/sdk]\n' % each for each in versions))

    def build(self, name='aspnet'):
        """Its exit status, and what it says."""
        with mock.patch.object(sys, 'argv', ['build.py', name]), \
                contextlib.redirect_stdout(io.StringIO()) as said, \
                contextlib.redirect_stderr(said):
            return build.main(), said.getvalue().strip()

    def asked(self):
        with open(self.base / 'asked', encoding='utf-8') as f:
            return json.load(f)

    def test_both_programs_are_published_and_noted_with_the_runtime_that_they_have(self):
        for name, program in (('aspnet', 'shop'), ('aspnet-techempower', 'techempower')):
            status, said = self.build(name)
            its = self.base / 'out' / name / 'publish' / program / 'release_linux-x64' / program
            self.assertEqual((status, said), (0, str(its)))
            self.assertIsNone(build.built.why_not(said))
            note = json.loads((its.parent / (program + '.sources')).read_text())
            self.assertEqual(note['compilers'], ['Microsoft.NETCore.App 10.0.99', 'MsQuic 2.6.0'])
            self.assertEqual((its.parent / 'libmsquic.so.2').read_text(), 'MsQuic')

    def test_it_is_asked_with_the_options_that_the_sdk_of_windows_gets(self):
        self.build()
        words, more, processors = self.asked()
        theirs = []

        def on_windows(command, program, _):
            theirs.append(command)
            Path(program).parent.mkdir(parents=True, exist_ok=True)
        with mock.patch.object(build, 'on_windows', on_windows), \
                mock.patch.object(build, 'path', str), \
                mock.patch.object(build, 'beside', lambda: 'beside.exe'), \
                mock.patch.object(build.dotnet_sdk, 'is_of_windows', lambda: True):
            build.aspnet()
        self.assertEqual(theirs, [['beside.exe', 'build', '3', build.DOTNET, *words]])
        for option in ('--self-contained', '-p:RestoreLockedMode=true', 'linux-x64'):
            self.assertIn(option, words)
        self.assertLessEqual(len(processors), 2)
        self.assertLessEqual(build.QUIET.items(), more.items())

    def test_what_it_fetches_goes_into_the_folder_of_the_installs(self):
        self.build()
        more = self.asked()[1]
        for name in ('DOTNET_CLI_HOME', 'NUGET_PACKAGES', 'NUGET_HTTP_CACHE_PATH'):
            self.assertTrue(more[name].startswith(str(self.base / 'bench/dotnet')), name)

    def test_without_an_sdk_that_is_new_enough_it_says_what_is_there(self):
        needs = "ASP.NET Core's server takes an SDK of .NET 10 or newer to build, and "
        for versions, found in (((), '`dotnet --list-sdks` names none'),
                                (('8.0.404', '9.0.310'),
                                 '`dotnet --list-sdks` names only 8.0.404, 9.0.310')):
            self.sdks(*versions)
            self.assertEqual(build.dotnet_sdk.why_not(), needs + found)
            self.assertEqual(self.build(), (1, 'build: ' + needs + found))
        for version in ('10.0.100', '11.0.100-preview.1'):
            self.sdks(version)
            self.assertEqual(build.dotnet_sdk.why_not(), '')
        self.dotnet.unlink()
        self.assertEqual(build.dotnet_sdk.why_not(),
                         needs + 'there is no `dotnet` on the PATH')
        self.assertFalse((self.base / 'asked').exists())

    def test_the_sdk_of_windows_is_taken_where_both_are_there(self):
        (self.base / 'bin/cmd.exe').symlink_to(self.dotnet)
        self.sdks()
        with mock.patch.object(build.dotnet_sdk, 'WINDOWS', str(self.dotnet)):
            self.assertTrue(build.dotnet_sdk.is_of_windows())
            self.assertEqual(build.dotnet_sdk.why_not(), '')
        with mock.patch.object(build.dotnet_sdk, 'WINDOWS', str(self.base / 'none')):
            self.assertFalse(build.dotnet_sdk.is_of_windows())  # Windows, without an SDK

    def test_without_msquic_nothing_is_built(self):
        self.quic.unlink()
        self.assertEqual(self.build(), (1, 'build: MsQuic is not there (libmsquic.so.2), which '
                                           'HTTP/3 takes'))
        self.assertFalse((self.base / 'asked').exists())

    def with_the_systems(self):
        """What the packages of the system bring is there, and nothing in the suite's folder."""
        shutil.rmtree(self.base / 'bench/debs')
        library = str(self.base / 'libmsquic.so.2.6.5')
        self.patch(mock.patch.object(build.installed.Installed, 'quic', lambda _: library))
        self.patch(mock.patch.object(build.installed, 'has_rust', lambda: self.rust))
        self.rust = True

    def test_msquic_of_the_system_is_not_copied_and_an_old_copy_goes(self):
        _, program = self.build()
        copy = Path(program).parent / 'libmsquic.so.2'
        self.assertTrue(copy.exists())
        self.with_the_systems()
        for _ in range(2):
            self.assertEqual(self.build(), (0, program))
            self.assertFalse(copy.exists())
        with open(program + '.sources', encoding='utf-8') as f:
            self.assertIn('MsQuic 2.6.5', json.load(f)['compilers'])

    def test_rust_is_that_of_the_system_or_of_the_suites_folder(self):
        cargo = self.base / 'bin/cargo'
        cargo.write_text('''#!%s
import json, os, sys
with open(%r, 'w') as out:
    json.dump([sys.argv, os.environ.get('RUSTUP_HOME'), os.environ.get('CARGO_HOME')], out)
os.makedirs(os.environ['CARGO_TARGET_DIR'] + '/release', exist_ok=True)
with open(os.environ['CARGO_TARGET_DIR'] + '/release/shop', 'w') as out:
    out.write('a program')
''' % (sys.executable, str(self.base / 'asked')))
        cargo.chmod(0o755)
        words = ['+1.101.0', 'build', '--profile', 'release', '--locked', '--jobs', '1', '--quiet',
                 '--bin', 'shop']
        own = self.base / 'bench/cargo/bin/cargo'
        self.assertEqual(self.build('tokio'), (1, 'build: Rust 1.101.0 is not there, by rustup'))
        own.parent.mkdir(parents=True)
        shutil.copy(cargo, own)
        program = str(self.base / 'out/tokio/release/shop')
        self.assertEqual(self.build('tokio'), (0, program))
        self.assertEqual(self.asked(), [[str(own), *words], str(self.base / 'bench/rustup'),
                                        str(self.base / 'bench/cargo')])
        self.with_the_systems()
        with mock.patch.dict(os.environ):
            for name in ('RUSTUP_HOME', 'CARGO_HOME'):
                os.environ.pop(name, None)
            self.assertEqual(self.build('tokio'), (0, program))
        self.assertEqual(self.asked(), [[str(cargo), *words], None, None])
        self.rust = False
        self.assertEqual(self.build('tokio')[0], 1)

    def test_a_build_that_fails_leaves_no_program_that_passes(self):
        _, program = self.build()
        (self.base / 'fails').write_text('')
        self.assertEqual(self.build()[0], 1)
        self.assertIsNotNone(build.built.why_not(program))
        self.assertFalse(os.path.exists(program))


class Built(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.servers = Path(tmp.name) / 'servers'
        (self.servers / 'one/src').mkdir(parents=True)
        (self.servers / 'other').mkdir()
        for name in ('build.py', 'one/main', 'one/src/part', 'other/main'):
            (self.servers / name).write_text(name)
        self.program = str(Path(tmp.name) / 'shop')
        self.build()

    def build(self):
        made_from = built.sources('one', self.servers)
        built.forget(self.program)
        Path(self.program).write_text('a program')
        built.note(self.program, 'one', made_from)

    def why_not(self):
        return built.why_not(self.program, self.servers)

    def test_a_server_of_these_sources_is_taken(self):
        self.assertIsNone(self.why_not())
        (self.servers / 'other/main').write_text('changed')
        self.assertIsNone(self.why_not())

    def test_lines_that_end_as_on_windows_are_no_change(self):
        """.NET on Windows writes its lock file so, and git shows no change of it."""
        (self.servers / 'one/main').write_bytes(b'a\nb\n')
        self.build()
        (self.servers / 'one/main').write_bytes(b'a\r\nb\r\n')
        self.assertIsNone(self.why_not())
        (self.servers / 'one/main').write_bytes(b'a\r\n\r\nb\r\n')
        self.assertIn('not built from the sources', self.why_not())

    def test_any_change_of_its_sources_refuses_it_until_it_is_built_again(self):
        def rename():
            (self.servers / 'one/src/part').rename(self.servers / 'one/src/apart')
        for change in (lambda: (self.servers / 'one/main').write_text('one/Main'),
                       lambda: (self.servers / 'one/src/part').write_text(''),
                       lambda: (self.servers / 'one/src/new').write_text(''),
                       lambda: (self.servers / 'build.py').write_text('other options'), rename):
            change()
            self.assertIn('not built from the sources', self.why_not())
            self.build()
            self.assertIsNone(self.why_not())

    def test_sources_that_change_back_after_a_build_refuse_it(self):
        """What a mutation run does."""
        main = self.servers / 'one/main'
        main.write_text('a fault')
        self.build()
        self.assertIsNone(self.why_not())
        main.write_text('one/main')
        self.assertIn('not built from the sources', self.why_not())

    def test_a_program_of_which_nothing_is_known_is_refused(self):
        built.forget(self.program)
        self.assertFalse(Path(self.program).exists())
        Path(self.program).write_text('a program')
        self.assertIn('nothing says', self.why_not())

    def test_what_a_server_needs_in_its_environment_lies_beside_its_sources(self):
        self.assertEqual(built.environment(self.program, self.servers), {})
        (self.servers / 'one/environment.json').write_text('{"A": "0"}')
        self.assertEqual(built.environment(self.program, self.servers), {'A': '0'})
        built.forget(self.program)  # as a server that another tool builds
        self.assertEqual(built.environment(self.program, self.servers), {})

    def test_asked_as_a_program_it_says_why_not(self):
        asked = [sys.executable, ROOT / 'benchmarks/suite/built.py']
        said = subprocess.run([*asked, self.program], capture_output=True, text=True, check=False)
        self.assertEqual((said.returncode, said.stdout), (
            1, '%s was not built from the sources that are there now: build it again\n'
            % self.program))
        built.note(self.program, 'tokio', built.sources('tokio'))
        said = subprocess.run([*asked, self.program], capture_output=True, text=True, check=False)
        self.assertEqual((said.returncode, said.stdout), (0, ''))
        self.assertEqual(subprocess.run(asked, capture_output=True, check=False).returncode, 2)

    def test_conformance_starts_no_such_program(self):
        ran = Path(self.program + '.ran')
        Path(self.program).write_text('#!/bin/sh\ntouch %s\n' % ran)
        Path(self.program).chmod(0o755)
        said = subprocess.run(
            [sys.executable, ROOT / 'benchmarks/suite/conformance.py', self.program],
            capture_output=True, text=True, check=False)
        self.assertEqual(said.returncode, 1)
        self.assertIn('not built from the sources', said.stderr)
        self.assertFalse(ran.exists())


class OfVtrsOwnBuild(unittest.TestCase):
    """Programs that ninja makes in build/PRESET of a checkout."""

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        tree = self.root / 'build/some-preset'
        tree.mkdir(parents=True)
        self.ninja = tree / 'build.ninja'
        self.ninja.write_text('rule copy\n command = cp $in $out\n generator = 1\n'
                              'build build.ninja: copy its-source\nbuild shop: copy source\n')
        shutil.copy(self.ninja, tree / 'its-source')
        self.source, self.shop = tree / 'source', tree / 'shop'
        self.source.write_text('it')
        subprocess.run(['ninja', '-C', tree, 'build.ninja', 'shop'], check=True,
                       capture_output=True)
        self.old = ('build/some-preset/shop is not of the sources that are there now: '
                    'tools/check.py build -p some-preset shop')

    def change(self, file):
        later = file.stat().st_mtime + 60
        os.utime(file, (later, later))

    def conformance(self, *words, status=0):
        """What it ends with and says, where the cases end with `status`; None for their part when
        they did not run."""
        import conformance  # noqa: PLC0415
        ran = mock.Mock(return_value=status)
        its = conformance.built
        with mock.patch.multiple(
                its, in_tree=lambda program, real=its.in_tree: real(program, self.root),
                not_built=lambda program, real=its.not_built: real(program, self.root)), \
                mock.patch.object(conformance, 'run', ran), \
                mock.patch.object(conformance.signal, 'signal', lambda *_: None), \
                mock.patch.object(conformance.kept_output, 'Output', mock.MagicMock()), \
                mock.patch.object(sys, 'argv', ['conformance.py', *map(str, words)]), \
                contextlib.redirect_stdout(io.StringIO()) as said, \
                contextlib.redirect_stderr(io.StringIO()) as why:
            return conformance.main(), ran.called, said.getvalue(), why.getvalue()

    def test_only_what_a_tree_of_this_checkout_makes_is_of_it(self):
        self.assertEqual(built.in_tree(str(self.shop), self.root), 'build/some-preset/shop')
        self.assertEqual(built.in_tree(os.path.relpath(self.shop), self.root),
                         'build/some-preset/shop')
        (self.root / 'build/suite/shop').mkdir(parents=True)  # servers/build.py's, without ninja
        for other in (self.root / 'build/suite/shop/shop', self.ninja.parent, self.root / 'shop',
                      self.root.parent / 'build/some-preset/shop', 'shop'):
            self.assertIsNone(built.in_tree(str(other), self.root), other)

    def test_conformance_takes_it_when_it_is_of_the_sources_that_are_there(self):
        self.assertEqual(self.conformance(self.shop), (0, True, '', ''))

    def test_conformance_refuses_it_when_a_source_changed(self):
        self.change(self.source)
        self.assertEqual(self.conformance(self.shop),
                         (1, False, '', 'conformance: %s\n' % self.old))

    def test_conformance_refuses_it_when_the_build_itself_changed(self):  # as by a CMake file
        self.change(self.ninja.parent / 'its-source')
        self.assertEqual(self.conformance(self.shop),
                         (1, False, '', 'conformance: %s\n' % self.old))

    def test_conformance_refuses_one_that_is_not_there(self):
        self.shop.unlink()
        self.assertEqual(self.conformance(self.shop), (1, False, '', 'conformance: build/some-'
                         'preset/shop is not there: tools/check.py build -p some-preset shop\n'))

    def test_an_old_one_that_is_asked_all_the_same_is_called_old_beside_its_result(self):
        self.assertEqual(self.conformance('--built-elsewhere', self.shop), (0, True, '', ''))
        self.change(self.source)
        for status in (0, 3):
            self.assertEqual(
                self.conformance('--built-elsewhere', self.shop, status=status),
                (status, True, 'This says nothing of the sources: %s\n' % self.old, ''))
        # What failed has its reason as the last line, which suite.py shows.
        self.assertEqual(self.conformance('--built-elsewhere', self.shop, status=1),
                         (1, True, '', ''))


if __name__ == '__main__':
    unittest.main()
