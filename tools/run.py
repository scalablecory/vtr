#!/usr/bin/env python3
"""Run an application for a developer to try: builds it, then starts it as a Linux process
or boots its UEFI image under QEMU with a host port forwarded to the guest's HTTP port,
with no timeout. Prints the URL to open; Ctrl-C stops it.

usage: tools/run.py APP [--host linux|uefi-x86_64|uefi-aarch64] [--port N] [--preset P]
                        [--build-dir DIR] [--no-build] [--interface IF]

The applications, their build target and artifact per host, and the Linux process's
arguments are the entries of tools/run_apps.json: adding an application is adding an
entry. A Linux entry's `args` may hold {port} (the --port), {interface} (--interface) and
{free_port} (a free loopback TCP port, a different one each time it appears).

The QEMU hosts boot through `qemu_run.py --serve --forward PORT:GUEST`: QEMU's user-mode
network (slirp), whose DHCP server gives the guest 10.0.2.15; only the host's loopback
reaches the forwarded port.
"""
import argparse
import json
import os
import socket
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
APPS_FILE = ROOT / 'tools' / 'run_apps.json'
QEMU_RUN = ROOT / 'tools' / 'test-runner' / 'qemu_run.py'

# Each host's default preset, and for the QEMU hosts qemu_run's --arch.
HOSTS = {
    'linux': {'preset': 'linux-gcc'},
    'uefi-x86_64': {'preset': 'kvm-x86_64', 'arch': 'x86_64'},
    'uefi-aarch64': {'preset': 'qemu-aarch64', 'arch': 'aarch64'},
}
DEFAULT_PORT = 8080


def load_apps(path=APPS_FILE):
    with open(path) as f:
        return json.load(f)


def port_number(text):
    """A TCP port, 1 to 65535."""
    try:
        port = int(text, 10)
    except ValueError:
        port = 0
    if not 0 < port < 65536:
        raise argparse.ArgumentTypeError('not a TCP port (1 to 65535): %r' % text)
    return port


def parse_args(argv, apps):
    """The command line, checked against `apps`: the application exists and has an entry
    for the host."""
    ap = argparse.ArgumentParser(prog='tools/run.py', description=__doc__.split('\n\n')[0])
    ap.add_argument('app', choices=sorted(apps), help='the application (tools/run_apps.json)')
    ap.add_argument('--host', choices=sorted(HOSTS), default='linux',
                    help='a Linux process, or a UEFI image booted under QEMU (default: linux)')
    ap.add_argument('--port', type=port_number, default=DEFAULT_PORT,
                    help='the host port the application is reached on (default: %d)'
                         % DEFAULT_PORT)
    ap.add_argument('--preset', help="the build preset (default: the host's)")
    ap.add_argument('--build-dir', type=Path,
                    help='the configured tree to find the artifact in (default: build/PRESET)')
    ap.add_argument('--no-build', action='store_true',
                    help='run what the tree holds, without building it first')
    ap.add_argument('--interface', default='lo',
                    help='linux: the interface whose address the application advertises over '
                         'mDNS (default: lo)')
    args = ap.parse_args(argv)
    if args.host not in apps[args.app]['hosts']:
        ap.error('%s has no %s build (hosts: %s)'
                 % (args.app, args.host, ', '.join(sorted(apps[args.app]['hosts']))))
    args.preset = args.preset or HOSTS[args.host]['preset']
    args.build_dir = args.build_dir or ROOT / 'build' / args.preset
    return args


def find_artifact(build_dir, name):
    """The one file called `name` under `build_dir`; exits when there is none or several."""
    found = sorted(p for p in Path(build_dir).rglob(name)
                   if p.is_file() and 'CMakeFiles' not in p.parts)
    if len(found) != 1:
        sys.exit('run.py: %s %s under %s' % ('no' if not found else 'several', name,
                                             build_dir) +
                 ('' if not found else ': ' + ', '.join(map(str, found))))
    return found[0]


def free_port():
    """A TCP port of the host's loopback that nothing listens on now."""
    with socket.socket() as s:
        s.bind(('127.0.0.1', 0))
        return s.getsockname()[1]


def linux_command(binary, template, port, interface, pick_port=free_port):
    """The Linux process's argv: `template` with {port}, {interface} and {free_port}
    replaced, each {free_port} by its own call of `pick_port`."""
    argv = [str(binary)]
    for arg in template:
        while '{free_port}' in arg:
            arg = arg.replace('{free_port}', str(pick_port()), 1)
        argv.append(arg.replace('{port}', str(port)).replace('{interface}', interface))
    return argv


def qemu_command(image, arch, port, guest_port):
    """qemu_run.py in serve mode: `image` under QEMU for `arch`, host loopback port `port`
    forwarded to the guest's `guest_port`."""
    return [sys.executable, str(QEMU_RUN), '--image', str(image), '--arch', arch, '--serve',
            '--forward', '%d:%d' % (port, guest_port)]


def command(args, apps, artifact):
    """What runs the application, and the URL it is reached at."""
    app = apps[args.app]
    entry = app['hosts'][args.host]
    url = 'http://127.0.0.1:%d/' % args.port
    if args.host == 'linux':
        return linux_command(artifact, entry.get('args', []), args.port, args.interface), url
    return qemu_command(artifact, HOSTS[args.host]['arch'], args.port,
                        app.get('guest_port', 80)), url


def main(argv=None):
    apps = load_apps()
    args = parse_args(argv, apps)
    entry = apps[args.app]['hosts'][args.host]
    if not args.no_build:
        built = subprocess.run([sys.executable, str(ROOT / 'tools' / 'check.py'), 'build', '-p',
                                args.preset, entry['target']])
        if built.returncode != 0:
            return built.returncode
    cmd, url = command(args, apps, find_artifact(args.build_dir, entry['file']))
    print('run.py: %s on %s at %s (Ctrl-C stops it)' % (args.app, args.host, url), flush=True)
    # The process replaces this one, so Ctrl-C reaches it directly: the Linux builds stop
    # on SIGINT, qemu_run.py stops its guest.
    os.execv(cmd[0], cmd)


if __name__ == '__main__':
    sys.exit(main())
