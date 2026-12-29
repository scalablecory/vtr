#!/usr/bin/env python3
"""system_resolver, through the example `host`, against dnsmasq in an unprivileged network
namespace: no question leaves the machine. An answer of 800 bytes comes in one packet, since
the question has an OPT record (RFC 6891): the same question without one is cut short, as this
script shows with a question of its own. One of 1,900 bytes comes over TCP.

Usage: dnsmasq_test.py HOST
"""
import os
import pathlib
import shutil
import socket
import struct
import subprocess
import sys
import time

ROOT = next(p for p in pathlib.Path(__file__).resolve().parents if (p / 'tools/netns').is_dir())
sys.path[:0] = [str(ROOT / 'tools/netns'), str(ROOT / 'libraries/net/dns/examples')]
import netns  # noqa: E402
import run_dir  # noqa: E402
from small_network import NO_RING, put_file, wire  # noqa: E402

ADDRESSES = {'small.test': 1, 'large.test': 50, 'huge.test': 120}


def fail(why):
    print('FAIL:', why)
    sys.exit(1)


def ask(name, opt):
    """dnsmasq's answer over UDP to a question of this script's, with an OPT record or not."""
    question = struct.pack('>6H', 7, 0x0100, 1, 0, 0, int(opt)) + wire(name) + b'\0\1\0\1'
    if opt:
        question += b'\0' + struct.pack('>HHIH', 41, 1232, 0, 0)
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
        s.settimeout(1)
        s.sendto(question, ('127.0.0.1', 53))
        return s.recv(4096)


def wait_until_it_answers(server, log):
    for _ in range(100):
        try:
            return ask('small.test', False)
        except OSError:
            time.sleep(0.05)
        if server.poll() is not None:
            break
    return fail('dnsmasq does not answer: ' + log.read_text())


def main():
    if len(sys.argv) != 2:
        fail(__doc__)
    if not shutil.which('dnsmasq'):
        print('SKIP: dnsmasq is not installed')
        return 77
    netns.reexec_in_netns(mount=True)
    netns.sh('ip', 'link', 'set', 'lo', 'up')
    put_file('/etc/resolv.conf', 'nameserver 127.0.0.1\n')
    tmp = pathlib.Path(run_dir.make('dns-linux-dnsmasq'))
    lines = [f'192.0.{at}.{i + 1} {name}\n' for at, (name, count) in enumerate(ADDRESSES.items())
             for i in range(count)]
    (tmp / 'hosts').write_text(''.join(lines))
    log = tmp / 'log'
    server = subprocess.Popen(
        ['dnsmasq', '--user=root', '--group=root', '--conf-file=/dev/null', '--no-resolv',
         '--keep-in-foreground', '--no-hosts', f'--addn-hosts={tmp}/hosts', '--local=/test/',
         '--listen-address=127.0.0.1', '--bind-interfaces', '--log-queries=proto',
         f'--log-facility={log}', f'--pid-file={tmp}/pid'],
        env=dict(os.environ, LD_PRELOAD=netns._shim(str(tmp))))
    try:
        wait_until_it_answers(server, log)
        for name, opt, whole in (('large.test', False, False), ('large.test', True, True),
                                 ('huge.test', True, False)):
            said = ask(name, opt)
            print(f'{name}, asked {"with" if opt else "without"} an OPT record: {len(said)} bytes')
            if bool(said[2] & 2) == whole or (whole and len(said) <= 512):
                fail('that is not what this test is about')
        for name, over_tcp in (('small.test', 0), ('large.test', 0), ('huge.test', 1)):
            before = len(log.read_text())
            p = subprocess.run([sys.argv[1], name], capture_output=True, text=True, timeout=30)
            if p.stdout.strip() == NO_RING:
                print('SKIP:', NO_RING)
                return 77
            asked = [line for line in log.read_text()[before:].splitlines() if 'query[A]' in line]
            print(f'{name}:', *asked, sep='\n  ')
            found = p.stdout.count(f'{name} has address 192.0.')
            if p.returncode != 0 or found != min(ADDRESSES[name], 4):
                fail(f'host found {found} addresses of {name}: {p.stdout!r} {p.stderr!r}')
            if (len(asked), sum('TCP' in line for line in asked)) != (1 + over_tcp, over_tcp):
                fail(f'{name} was asked otherwise than once over UDP and {over_tcp} times over TCP')
    finally:
        server.terminate()
        server.wait(timeout=10)
    print('PASS')
    return 0


if __name__ == '__main__':
    sys.exit(main())
