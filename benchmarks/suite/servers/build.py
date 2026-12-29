#!/usr/bin/env python3
"""Builds a server of the shop for Linux and prints where its program is.

  build.py aspnet     # with the .NET SDK of Windows, from WSL; nothing of .NET is needed in WSL
  build.py tokio      # with Rust from database.py's folder, which keeps the crates too
  build.py tokio-quick   # the same, hardly optimized, for a test after each change: never measured

No tier builds these servers (decision 0285 item 2): they need the network once, for the packages
that their lock files name. A build has two processors at most.
"""
import contextlib
import os
import shutil
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
import database  # noqa: E402

RUST = '1.101.0'
OUT = os.path.join(os.path.dirname(os.path.dirname(os.path.dirname(HERE))), 'build/suite')
DOTNET = r'C:\Program Files\dotnet\dotnet.exe'
# No telemetry, no certificate or PATH of its own, and no process that stays.
QUIET = {'DOTNET_CLI_TELEMETRY_OPTOUT': '1', 'DOTNET_NOLOGO': '1',
         'DOTNET_GENERATE_ASPNET_CERTIFICATE': 'false', 'DOTNET_ADD_GLOBAL_TOOLS_TO_PATH': 'false',
         'DOTNET_CLI_WORKLOAD_UPDATE_NOTIFY_DISABLE': '1', 'MSBUILDDISABLENODEREUSE': '1',
         'DOTNET_CLI_USE_MSBUILD_SERVER': '0'}


def aspnet():
    program = os.path.join(OUT, 'aspnet/publish/shop/release_linux-x64/shop')
    # "start" ends well when the build failed: then no program is there, and not the last one.
    with contextlib.suppress(FileNotFoundError):
        os.remove(program)
    project = subprocess.run(['wslpath', '-w', os.path.join(HERE, 'aspnet/shop.csproj')],
                             capture_output=True, text=True, check=True).stdout.strip()
    subprocess.run(
        ['cmd.exe', '/c', 'start', '/b', '/wait', '/low', '/affinity', '3', '', DOTNET, 'publish',
         project, '-c', 'Release', '-r', 'linux-x64', '--self-contained', '-m:2',
         '--disable-build-servers', '-p:RestoreLockedMode=true', '-v:quiet'],
        cwd='/mnt/c', check=True, env={**os.environ, **QUIET, 'WSLENV': ':'.join(QUIET)})
    os.chmod(program, 0o755)  # Windows writes it, without the right to run
    # The runtime looks for MsQuic beside its own libraries first.
    shutil.copy(os.path.join(database.folder(), 'debs/usr/lib/x86_64-linux-gnu/libmsquic.so.2'),
                os.path.dirname(program))
    return program


def tokio(profile='release'):
    installed = database.folder()
    out = os.path.join(OUT, 'tokio')
    subprocess.run(
        ['nice', os.path.join(installed, 'cargo/bin/cargo'), '+' + RUST, 'build', '--profile',
         profile, '--locked', '--jobs', '1', '--quiet'],
        cwd=os.path.join(HERE, 'tokio'), check=True,
        env={**os.environ, 'RUSTUP_HOME': os.path.join(installed, 'rustup'),
             'CARGO_HOME': os.path.join(installed, 'cargo'), 'CARGO_TARGET_DIR': out})
    return os.path.join(out, profile, 'shop')


def main():
    servers = {'aspnet': aspnet, 'tokio': tokio, 'tokio-quick': lambda: tokio('quick')}
    if len(sys.argv) != 2 or sys.argv[1] not in servers:
        print(__doc__.strip(), file=sys.stderr)
        return 2
    try:
        print(servers[sys.argv[1]]())
    except (OSError, subprocess.CalledProcessError) as why:
        print('build:', why, file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
