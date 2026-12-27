#!/usr/bin/env python3
"""The plant pot's image on a PC of QEMU, in a network namespace of the test's own: it gets its
address from QEMU's DHCP server, says the lines of --expect in their order, is thirsty, is
watered, and is fine then."""
import argparse
import http.client
import os
import pathlib
import shutil
import subprocess
import sys
import time

ROOT = pathlib.Path(__file__).resolve().parents[3]
for place in ('tools/netns', 'tools/test-runner'):
    sys.path.insert(0, str(ROOT / place))
import netns  # noqa: E402
import qemu_run  # noqa: E402
import run_dir  # noqa: E402

PORT = 8080  # of this machine's loopback, for the pot's 80
SLOWER = {'x86_64': 1, 'aarch64': 3}  # emulated, not run by the processor


def ask(method, path):
    """The status and the text of the pot's answer."""
    pot = http.client.HTTPConnection('127.0.0.1', PORT, timeout=20)
    try:
        pot.request(method, path)
        answer = pot.getresponse()
        return answer.status, answer.read().decode()
    finally:
        pot.close()


def in_order(lines, shown):
    """Whether `shown` has each of `lines`, one after the other."""
    at = 0
    for line in lines:
        at = shown.find(line, at) + len(line)
        if at < len(line):
            return False
    return True


def main():
    options = argparse.ArgumentParser(description=__doc__)
    options.add_argument('image')
    options.add_argument('--arch', default='x86_64', choices=SLOWER)
    options.add_argument('--expect', nargs='+', default=['serving on http://pot.local/'])
    options = options.parse_args()
    netns.reexec_in_netns()
    subprocess.run(['ip', 'link', 'set', 'lo', 'up'], check=True)
    tmp, out = run_dir.make('plant_pot'), qemu_run.output_file()
    variables, disk = os.path.join(tmp, 'vars.fd'), os.path.join(tmp, 'esp.img')
    shutil.copy(qemu_run.vars_template(options.arch), variables)
    shutil.copy(options.image, disk)
    command = qemu_run.qemu_command(disk, variables, arch=options.arch,
                                    devices=['e1000e,netdev=n0,romfile='])
    command += ['-netdev', qemu_run.user_netdev([(PORT, 80)])]
    pc = subprocess.Popen(command, stdin=subprocess.DEVNULL, stdout=out, stderr=subprocess.STDOUT)

    def shown():
        out.seek(0)
        return out.read()

    try:
        end = time.monotonic() + 40 * SLOWER[options.arch]
        while not in_order(options.expect, shown()):
            if pc.poll() is not None or time.monotonic() > end:
                print('FAIL: it does not say', options.expect)
                return 1
            time.sleep(0.05)
        answers = [ask(*what) for what in (('GET', '/'), ('PUT', '/water'), ('GET', '/'))]
        wanted = [(200, 'I am thirsty\n'), (204, ''), (200, 'I am fine\n')]
        if answers != wanted:
            print('FAIL: it answers', answers)
            return 1
    finally:
        pc.kill()
        pc.wait()
        print(shown())
    return 0


if __name__ == '__main__':
    sys.exit(main())
