#!/usr/bin/env python3
"""Builds a server of the shop and prints where its program is.

  build.py aspnet     # with the .NET SDK of Windows, from WSL, which needs nothing of .NET then;
                      # where there is none, with the `dotnet` on the PATH (dotnet_sdk.py), and
                      # its packages go into database.py's folder
  build.py tokio      # with the system's Rust, or that of database.py's folder (installed.py)
  build.py tokio-quick   # the same, hardly optimized, for a test after each change: never measured
  build.py aspnet-windows, build.py tokio-windows
                      # for Windows, with its SDK and the Rust that is there
  build.py aspnet-techempower, tokio-techempower, or one of them with -windows behind it
                      # the programs for TechEmpower's tests, after the entries there: Rust makes
                      # its own for the processor of this computer alone

What is built for Windows, and the crates for it, are in the folder vtr-suite of the user's folder
for temporary files there, some 1.3 GB for each checkout; the crates are for all. No tier builds
these servers (decision 0285 item 2): they need the network once, for the packages that their lock
files name. A build has two processors at most.
Beside each program a note says from which sources it was made (built.py).
"""
import glob
import hashlib
import os
import re
import shutil
import subprocess
import sys
import tarfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
import built  # noqa: E402
import database  # noqa: E402
import dotnet_sdk  # noqa: E402
import installed  # noqa: E402

OUT = os.path.join(os.path.dirname(os.path.dirname(os.path.dirname(HERE))), 'build/suite')
DOTNET = r'C:\Program Files\dotnet\dotnet.exe'
# No telemetry, no certificate or PATH of its own, and no process that stays.
QUIET = {'DOTNET_CLI_TELEMETRY_OPTOUT': '1', 'DOTNET_NOLOGO': '1',
         'DOTNET_GENERATE_ASPNET_CERTIFICATE': 'false', 'DOTNET_ADD_GLOBAL_TOOLS_TO_PATH': 'false',
         'DOTNET_CLI_WORKLOAD_UPDATE_NOTIFY_DISABLE': '1', 'MSBUILDDISABLENODEREUSE': '1',
         'DOTNET_CLI_USE_MSBUILD_SERVER': '0'}
# What cargo builds beside the profile, and more for its environment.
SHOP = 'shop', ['--bin', 'shop'], {}
TECHEMPOWER = ('techempower', ['--bin', 'techempower', '--features', 'techempower'],
               {'RUSTFLAGS': '-C target-cpu=native'})
# How the one build runs that makes beside.exe, which runs all others on Windows.
START = ['cmd.exe', '/c', 'start', '/b', '/wait', '/low', '/affinity', '3', '']


def windows_folder(name):
    """A folder of Windows by its variable there, as WSL has it."""
    said = subprocess.run(['cmd.exe', '/c', 'echo %' + name + '%'], cwd='/mnt/c', check=True,
                          capture_output=True, text=True).stdout.strip()
    return subprocess.run(['wslpath', said], check=True, capture_output=True,
                          text=True).stdout.strip()


def path(name):
    """As Windows has it."""
    return subprocess.run(['wslpath', '-w', name], capture_output=True, text=True,
                          check=True).stdout.strip()


def on_windows(command, program, more):
    """Runs a program of Windows that makes `program`; `more` is for its environment."""
    built.forget(program)
    with subprocess.Popen(command, cwd='/mnt/c', stdin=subprocess.PIPE,  # which our end closes
                          env={**os.environ, **more, 'WSLENV': ':'.join(more)}) as builder:
        if builder.wait() != 0:
            raise subprocess.CalledProcessError(builder.returncode, command)
    os.chmod(program, 0o755)  # Windows writes it, without the right to run


def here(command, program, more):
    """The same as on_windows with a program of this system, and as many processors."""
    built.forget(program)
    two = ','.join(map(str, sorted(os.sched_getaffinity(0))[:2]))
    subprocess.run(['nice', 'taskset', '-c', two, *command], cwd=HERE, stdin=subprocess.DEVNULL,
                   env={**os.environ, **more}, check=True)


def publish(project, system, *more):
    """The words behind `dotnet`; `project` is a path as that system has it."""
    return ['publish', project, '-c', 'Release', '-r', system, '-m:2', '--disable-build-servers',
            '-v:quiet', *more]


def published(project, system, out):
    name = os.path.basename(project).removesuffix('.csproj')
    return os.path.join(out, 'publish', name, 'release_' + system,
                        name + ('.exe' if system == 'win-x64' else ''))


def dotnet(start, project, system, out, *more):
    program = published(project, system, out)
    on_windows([*start, DOTNET, *publish(path(os.path.join(HERE, project)), system, *more)],
               program, QUIET)
    return program


def aspnet(project='aspnet/shop.csproj'):
    if why := dotnet_sdk.why_not():
        raise OSError(why)
    its = installed.Installed(database.folder())
    if (quic := its.quic()) is None:
        raise OSError('MsQuic is not there (%s), which HTTP/3 takes' % installed.QUIC)
    out = os.path.join(OUT, os.path.dirname(project))
    options = 'linux-x64', '--self-contained', '-p:RestoreLockedMode=true'
    if dotnet_sdk.is_of_windows():
        program = dotnet([beside(), 'build', '3'], project, options[0], out, *options[1:])
    else:
        program = published(project, options[0], out)
        # What it would leave in the user's folder goes where the crates are too.
        kept = os.path.join(database.folder(), 'dotnet')
        here(['dotnet', *publish(os.path.join(HERE, project), *options)], program,
             {**QUIET, 'DOTNET_CLI_HOME': kept, 'NUGET_PACKAGES': os.path.join(kept, 'packages'),
              'NUGET_HTTP_CACHE_PATH': os.path.join(kept, 'http-cache')})
    # The runtime looks beside its own libraries first, and then where the system has them.
    beside_it = os.path.join(os.path.dirname(program), installed.QUIC)
    if its.is_own:
        shutil.copy(quic, beside_it)
    elif os.path.exists(beside_it):  # of a build before
        os.remove(beside_it)
    return program


def of_this_checkout(every):
    """Its own folder in `every`, which has one for each: Windows lets nobody write a program that
    runs, and another checkout's may. The folders of those that are gone go too."""
    for note in glob.glob(os.path.join(every, '*/checkout')):
        with open(note, encoding='utf-8') as f:
            gone = not os.path.isdir(f.read())
        if gone:
            shutil.rmtree(os.path.dirname(note), ignore_errors=True)
    # A short name, since some programs there take no path of more than 260 characters.
    mine = os.path.join(every, hashlib.sha256(HERE.encode()).hexdigest()[:8])
    os.makedirs(mine, exist_ok=True)
    with open(os.path.join(mine, 'checkout'), 'w', encoding='utf-8') as f:
        f.write(HERE)
    return mine


def windows_out():
    return of_this_checkout(os.path.join(windows_folder('TEMP'), 'vtr-suite'))


def for_windows(start, project, *more):
    """With the runtime that is installed there, as a program of Windows usually comes."""
    out = os.path.join(windows_out(), os.path.dirname(project))
    os.makedirs(out, exist_ok=True)
    return dotnet(start, project, 'win-x64', out, '--no-self-contained',
                  '-p:ArtifactsPath=' + path(out), *more)


def beside():
    """What starts a program on Windows for us (Beside.cs). One that is there and from these
    sources stays, since it may be running for a test."""
    program = os.path.join(windows_out(), 'beside/publish/beside/release_win-x64/beside.exe')
    if built.why_not(program) or not os.path.exists(program):
        made_from = built.sources('beside')
        program = for_windows(START, 'beside/beside.csproj')
        built.note(program, 'beside', made_from)
    return program


def aspnet_windows(project='aspnet/shop.csproj'):
    return for_windows([beside(), 'build', '3'], project, '-p:RestoreLockedMode=true')


def tokio(profile='release', what=SHOP):
    name, which, more = what
    cargo, homes = installed.Installed(database.folder()).cargo()
    if not cargo:
        raise OSError('Rust %s is not there, by rustup' % installed.RUST)
    out = os.path.join(OUT, 'tokio')
    program = os.path.join(out, profile, name)
    built.forget(program)
    subprocess.run(
        ['nice', *cargo, 'build', '--profile', profile, '--locked', '--jobs', '1', '--quiet',
         *which],
        cwd=os.path.join(HERE, 'tokio'), check=True,
        env={**os.environ, **more, **homes, 'CARGO_TARGET_DIR': out})
    return program


def unpacked(crates):
    """Each package that cargo has unpacked in `crates` and that is not whole any more, with the
    time at which it lost files."""
    for package in sorted(glob.glob(os.path.join(crates, 'registry/src/*/*/'))):
        package = package.rstrip('/')
        archive = package.replace('/registry/src/', '/registry/cache/') + '.crate'
        if not os.path.exists(archive):
            yield package, 0  # nothing says what it had, nor since when
            continue
        there = {os.path.relpath(os.path.join(folder, name), os.path.dirname(package))
                 for folder, _, names in os.walk(package) for name in names}
        with tarfile.open(archive) as files:
            gone = [each.name for each in files if each.isfile() and each.name not in there]
        if gone:
            folders = {os.path.join(os.path.dirname(package), os.path.dirname(name))
                       for name in gone}
            yield package, max(os.path.getmtime(folder) if os.path.isdir(folder) else
                               os.path.getmtime(package) for folder in folders)


def mend(every):
    """Windows' folder for temporary files gets cleaned, and what goes first are the files of
    `every`/cargo that nobody read lately. Cargo does not see it, and a package's own build script
    may leave out what is missing: a program was not linked for want of routines that aws-lc-sys
    brings along. So such a package is unpacked again, from the archive that is there, and the files
    that its script made since go, in the folder of each checkout."""
    count, scripts = 0, set()
    for package, when in unpacked(os.path.join(every, 'cargo')):
        name = re.sub(r'-\d+\.\d+\.\d+.*', '', os.path.basename(package))
        for made in glob.glob(os.path.join(every, '*/tokio/*/build', name + '-*')):
            if (re.fullmatch(name + '-[0-9a-f]{16}', os.path.basename(made)) and
                    glob.glob(os.path.join(made, 'out/*')) and  # else it only told of settings
                    os.path.getmtime(made) > when):
                its = os.path.join(os.path.dirname(os.path.dirname(made)), '.fingerprint',
                                   os.path.basename(made))
                shutil.rmtree(its, ignore_errors=True)  # by which cargo takes it for done
                shutil.rmtree(made)
                scripts.add(name)
        shutil.rmtree(package)  # the last, so that a mend that was stopped goes on
        count += 1
    if count:
        print('build: files were gone from %d packages, which are unpacked again. Built anew: %s'
              % (count, ', '.join(sorted(scripts)) or 'none'), file=sys.stderr)


def tokio_windows(what=SHOP):
    """By the compiler that is there. Its own cargo is called, since rustup's might fetch another
    one."""
    name, which, more = what
    found = glob.glob(os.path.join(windows_folder('USERPROFILE'),
                                   '.rustup/toolchains/*-x86_64-pc-windows-msvc/bin'))
    if len(found) != 1:
        raise OSError('%d compilers of Rust on Windows, not one' % len(found))
    helper = beside()
    out = os.path.join(windows_out(), 'tokio')
    # For every checkout: cargo lets one at a time write there.
    every = os.path.join(windows_folder('TEMP'), 'vtr-suite')
    crates = os.path.join(every, 'cargo')
    for folder in (out, crates):
        os.makedirs(folder, exist_ok=True)
    mend(every)
    program = os.path.join(out, 'release', name + '.exe')
    tools = path(found[0])
    on_windows([helper, 'build', '3', tools + r'\cargo.exe', 'build', '--release', '--locked',
                '--jobs', '1', '--manifest-path', path(os.path.join(HERE, 'tokio/Cargo.toml')),
                *which],
               program,
               {**more, 'CARGO_HOME': path(crates), 'CARGO_TARGET_DIR': path(out),
                'RUSTC': tools + r'\rustc.exe', 'RUSTDOC': tools + r'\rustdoc.exe',
                'AWS_LC_SYS_PREBUILT_NASM': '1'})  # the crate brings what an assembler would make
    return program


TECHEMPOWER_ASPNET = 'aspnet-techempower/techempower.csproj'
# The folder of each one's sources, and what builds it.
SERVERS = {
    'aspnet': ('aspnet', aspnet),
    'aspnet-windows': ('aspnet', aspnet_windows),
    'aspnet-techempower': ('aspnet-techempower', lambda: aspnet(TECHEMPOWER_ASPNET)),
    'aspnet-techempower-windows': ('aspnet-techempower',
                                   lambda: aspnet_windows(TECHEMPOWER_ASPNET)),
    'tokio': ('tokio', tokio),
    'tokio-quick': ('tokio', lambda: tokio('quick')),
    'tokio-windows': ('tokio', tokio_windows),
    'tokio-techempower': ('tokio', lambda: tokio(what=TECHEMPOWER)),
    'tokio-techempower-windows': ('tokio', lambda: tokio_windows(TECHEMPOWER)),
}


def main():
    if len(sys.argv) != 2 or sys.argv[1] not in SERVERS:
        print(__doc__.strip(), file=sys.stderr)
        return 2
    server, build = SERVERS[sys.argv[1]]
    try:
        made_from = built.sources(server)
        program = build()
        more = []
        if sys.argv[1] in ('aspnet', 'aspnet-techempower'):  # on Windows .NET brings its own
            quic = installed.Installed(database.folder()).quic()
            more = ['MsQuic ' + installed.quic_version(quic)]
        built.note(program, server, made_from, *more)
        print(program)
    except (OSError, subprocess.CalledProcessError) as why:
        print('build:', why, file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
