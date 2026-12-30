#!/usr/bin/env python3
"""tests/every_core_image.cpp on a PC of QEMU with several processor cores and one network card of
one queue, in a network namespace of the test's own: each core says that its network keeps the
contract, visitors ask at one port until each core has answered, and one of them ends it."""
import argparse
import os
import pathlib
import shutil
import socket
import subprocess
import sys
import time

ROOT = pathlib.Path(__file__).resolve().parents[3]
for place in ('tools/netns', 'tools/test-runner'):
    sys.path.insert(0, str(ROOT / place))
import netns  # noqa: E402
import qemu_run  # noqa: E402
import run_dir  # noqa: E402

PORT = 8080  # of this machine's loopback, for the PC's 80
SLOWER = {'x86_64': 1, 'aarch64': 3}  # emulated, not run by the processor
CASES = 11  # of the network's contract


def ask(what):
    """What the core that a new connection reached answers."""
    with socket.create_connection(('127.0.0.1', PORT), timeout=20) as line:
        line.settimeout(20)
        line.sendall(what)
        return line.recv(8).decode()


def main():
    options = argparse.ArgumentParser(description=__doc__)
    options.add_argument('image')
    options.add_argument('--arch', default='x86_64', choices=SLOWER)
    options.add_argument('--cores', type=int, default=4)
    options = options.parse_args()
    cores, slower = options.cores, SLOWER[options.arch]
    netns.reexec_in_netns()
    subprocess.run(['ip', 'link', 'set', 'lo', 'up'], check=True)
    tmp, out = run_dir.make('every_core'), qemu_run.output_file()
    variables, disk = os.path.join(tmp, 'vars.fd'), os.path.join(tmp, 'esp.img')
    shutil.copy(qemu_run.vars_template(options.arch), variables)
    shutil.copy(options.image, disk)
    command = qemu_run.qemu_command(disk, variables, arch=options.arch, smp=cores,
                                    devices=['e1000e,netdev=n0,romfile='])
    command += ['-netdev', qemu_run.user_netdev([(PORT, 80)])]
    pc = subprocess.Popen(command, stdin=subprocess.DEVNULL, stdout=out, stderr=subprocess.STDOUT)

    def shown():
        out.seek(0)
        return out.read()

    try:
        ready = ['every core: core %d of %d: %d cases hold\n' % (core, cores, CASES)
                 for core in range(cores)]
        end = time.monotonic() + 60 * slower
        while not all(line in shown() for line in ready):
            if pc.poll() is not None or time.monotonic() > end:
                print('FAIL: not every core has kept the contract')
                return 1
            time.sleep(0.05)
        # A core has a visitor with the chance 1 / cores, so 200 miss one of four in one run of
        # 10^24: a core that none of them reached answers nobody.
        heard = [ask(b'?') for _ in range(200)]
        for core in range(cores):
            print('core %d answered %d of %d' % (core, heard.count(str(core)), len(heard)))
        if set(heard) != {str(core) for core in range(cores)}:
            print('FAIL: the answers are', sorted(set(heard)))
            return 1
        ask(b'q')
        status = pc.wait(timeout=30 * slower)
        last = ['every core: 201 guests, and all have ended\n',
                'every core: a second program ran on %d\n' % cores]
        if status != qemu_run.SUCCESS or not all(line in shown() for line in last):
            print('FAIL: it ended with', status)
            return 1
    finally:
        pc.kill()
        pc.wait()
        print(shown())
    return 0


if __name__ == '__main__':
    sys.exit(main())
