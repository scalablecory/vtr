#!/usr/bin/env python3
"""The ferry's image on a PC of QEMU with four processor cores, in a network namespace of the
test's own: over HTTP and HTTPS each core answers, a connection stays on its core, all have one
certificate, and of the 40 seats each is sold once, whichever core is asked."""
import argparse
import collections
import concurrent.futures
import hashlib
import http.client
import json
import os
import pathlib
import shutil
import ssl
import subprocess
import sys
import time

ROOT = pathlib.Path(__file__).resolve().parents[3]
for place in ('tools/netns', 'tools/test-runner'):
    sys.path.insert(0, str(ROOT / place))
import netns  # noqa: E402
import qemu_run  # noqa: E402
import run_dir  # noqa: E402

CORES, SEATS = 4, 40
PORTS = {'http': (8080, 80), 'https': (8443, 443)}  # of this machine's loopback, and the PC's
SLOWER = {'x86_64': 1, 'aarch64': 3}  # emulated, not run by the processor


def connect(scheme):
    """A connection to the ferry, not open yet."""
    port = PORTS[scheme][0]
    if scheme == 'http':
        return http.client.HTTPConnection('127.0.0.1', port, timeout=60)
    trusting = ssl.create_default_context()
    trusting.check_hostname = False
    trusting.verify_mode = ssl.CERT_NONE  # the test compares the certificates itself
    return http.client.HTTPSConnection('127.0.0.1', port, timeout=60, context=trusting)


def ask(line, method, path):
    """The status and the answer, as JSON."""
    line.request(method, path)
    answer = line.getresponse()
    body = answer.read()
    return answer.status, json.loads(body) if body and answer.status == 200 else None


def visit(scheme):
    """The core that a new connection reaches, asked three times, and the certificate's sum."""
    line = connect(scheme)
    try:
        cores = {ask(line, 'GET', '/core')[1]['core'] for _ in range(3)}
        proof = line.sock.getpeercert(binary_form=True) if scheme == 'https' else b''
    finally:
        line.close()
    if len(cores) != 1:
        raise AssertionError('one connection was on the cores %s' % cores)
    return cores.pop(), hashlib.sha256(proof).hexdigest()


def buy(scheme):
    """The number of the seat, or None."""
    line = connect(scheme)
    try:
        status, answer = ask(line, 'POST', '/seats')
    finally:
        line.close()
    if status not in (200, 409):
        raise AssertionError('a seat has the status %d' % status)
    return answer['seat'] if status == 200 else None


def check():
    """What is wrong with the ferry, or None."""
    with concurrent.futures.ThreadPoolExecutor(8) as visitors:
        for scheme in PORTS:
            visits = list(visitors.map(visit, [scheme] * 100))
            cores = collections.Counter(core for core, _ in visits)
            print(scheme, 'visits of each core:', dict(sorted(cores.items())))
            if set(cores) != set(range(CORES)):
                return 'not every core answers over ' + scheme
            if len({proof for _, proof in visits}) != 1:
                return 'the cores have several certificates'
        seats = list(visitors.map(buy, ['http', 'https'] * SEATS))
    sold = sorted(seat for seat in seats if seat is not None)
    if sold != list(range(1, SEATS + 1)):
        return 'the seats sold are %s' % sold
    left = ask(connect('http'), 'GET', '/seats')
    return None if left == (200, {'free': 0}) else 'at the end there are left: %s' % (left,)


def main():
    options = argparse.ArgumentParser(description=__doc__)
    options.add_argument('image')
    options.add_argument('--arch', default='x86_64', choices=SLOWER)
    options = options.parse_args()
    netns.reexec_in_netns()
    subprocess.run(['ip', 'link', 'set', 'lo', 'up'], check=True)
    tmp, out = run_dir.make('ferry'), qemu_run.output_file()
    variables, disk = os.path.join(tmp, 'vars.fd'), os.path.join(tmp, 'esp.img')
    shutil.copy(qemu_run.vars_template(options.arch), variables)
    shutil.copy(options.image, disk)
    command = qemu_run.qemu_command(disk, variables, arch=options.arch, smp=CORES,
                                    devices=['e1000e,netdev=n0,romfile='])
    command += ['-netdev', qemu_run.user_netdev(list(PORTS.values()))]
    pc = subprocess.Popen(command, stdin=subprocess.DEVNULL, stdout=out, stderr=subprocess.STDOUT)

    def shown():
        out.seek(0)
        return out.read()

    try:
        # One server to the person at the console: each line once.
        ready = ['serving on http://ferry.local/seats',
                 'serving on https://10.0.2.15:443/seats, on %d cores' % CORES]
        end = time.monotonic() + 60 * SLOWER[options.arch]
        while not all(line in shown() for line in ready):
            if pc.poll() is not None or time.monotonic() > end:
                print('FAIL: it does not say', ready)
                return 1
            time.sleep(0.05)
        wrong = check()
        if wrong is None and any(shown().count(line) != 1 for line in ready):
            wrong = 'a line is there more than once'
        if wrong is not None:
            print('FAIL:', wrong)
            return 1
    finally:
        pc.kill()
        pc.wait()
        print(shown())
    return 0


if __name__ == '__main__':
    sys.exit(main())
