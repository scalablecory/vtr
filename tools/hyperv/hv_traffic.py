#!/usr/bin/env python3
"""Boot web_app_hyperv_test's VHDX on Hyper-V, and send it traffic with Windows' curl.exe.

WSL has no route to the VM, and Windows has. curl.exe asks only the address that this run's
own console printed, if it is a private one of the Default Switch's network, and only while
the run goes on; with no proxy, no configuration file and an end to each call. What it gets
goes to this program, and nothing stays on the Windows side.

usage: hv_traffic.py IMAGE.vhdx load|flap [--seconds N] [--event SECONDS:ACTION]...
  load: requests, 10 s of chargen, 512 MiB to discard, then both at once
  flap: a transfer each way across the --event options, which take the link down and up
What the image sends is compared with what it should be. What it receives is counted by it,
not compared. Exit status: 0 if all of it was right.
"""
import argparse
import ipaddress
import pathlib
import re
import subprocess
import sys
import threading
import time

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import hv_run  # noqa: E402

CURL = '/mnt/c/Windows/System32/curl.exe'
SWITCH = ipaddress.ip_network('172.16.0.0/12')  # where the Default Switch takes its network
CALL_SECONDS_MAX = 120
GREETING = 'Hello from vtr!\nhost: vtr.local\n'
SHOWN = ('netvsc.', 'tcp.retransmissions', 'tcp.bad_segments', 'net.bad_tcp', 'net.no_buffer',
         'bulk.')
MIB = 1 << 20


def pattern(size):
    """The first `size` bytes of chargen (RFC 864; platforms/web-host's bulk.hpp)."""
    lines = b''.join(bytes(32 + (n + c) % 95 for c in range(72)) + b'\r\n' for n in range(95))
    return (lines * (size // len(lines) + 1))[:size]


def address_of(console):
    """The address the image said last; ends the program unless the switch could have given it."""
    found = re.findall(r'^address (\S+) at', console, re.M)
    if not found:
        sys.exit('hv_traffic: the console names no address')
    try:
        address = ipaddress.ip_address(found[-1])
    except ValueError:
        sys.exit('hv_traffic: not an address: ' + found[-1])
    if address not in SWITCH:
        sys.exit('hv_traffic: not an address of the Default Switch: %s' % address)
    return str(address)


def curl_command(address, options, port, path, seconds):
    if not 0 < seconds <= CALL_SECONDS_MAX:
        raise ValueError('a call of %s seconds' % seconds)
    return [CURL, '-q', '-sS', '--noproxy', '*', *options, '--max-time', str(seconds),
            'http://%s:%d%s' % (address, port, path)]


class Run:
    def __init__(self, args):
        self.out = hv_run.RUNNER / 'out'
        self.before = set(self.out.iterdir())
        command = [sys.executable, str(HERE / 'hv_run.py'), str(args.image), '--network',
                   '--seconds', str(args.seconds)]
        for event in args.event:
            command += ['--event', event]
        if getattr(args, 'screens', None):  # hv_hello.py's
            command += ['--screens', str(args.screens)]
        self.process = subprocess.Popen(command, stdout=subprocess.PIPE, text=True)
        self.address = None

    def alive(self):
        return self.process.poll() is None

    def console(self):
        for folder in set(self.out.iterdir()) - self.before:
            path = folder / 'console.txt'
            if path.exists():
                return path.read_text(errors='replace')
        return ''

    def wait(self, text, seconds, seen=0):
        """Whether the console says `text` more than `seen` times within `seconds`."""
        until = time.monotonic() + seconds
        while self.alive() and time.monotonic() < until:
            if self.console().count(text) > seen:
                return True
            time.sleep(0.25)
        return False

    def curl(self, *options, port=80, path='/', seconds=10, data=None):
        if not self.alive():
            sys.exit('hv_traffic: the run is over')
        # A Windows program needs a folder that Windows has.
        return subprocess.run(curl_command(self.address, options, port, path, seconds),
                              input=data, capture_output=True, check=False, cwd='/mnt/c/Windows')

    def stats(self):
        got = self.curl(path='/stats').stdout.decode(errors='replace')
        return {k: int(v) for k, v in re.findall(r'^(\S+) (\d+)', got, re.M)}


def requests(run, count, what, *options):
    began = time.monotonic()
    got = run.curl('-w', '%{http_code}\\n', *options, path='/?[1-%d]' % count, seconds=60)
    text = got.stdout.decode(errors='replace')
    good, codes = text.count(GREETING), len(re.findall(r'^200$', text, re.M))
    print('%s: %d asked, %d greetings, %d answers of 200, %.1f s' % (
        what, count, good, codes, time.monotonic() - began))
    return good == codes == count


def chargen(run, seconds, results):
    body = run.curl('--http0.9', port=19, seconds=seconds).stdout
    results['chargen'] = bool(body) and body == pattern(len(body))
    print('chargen: %d bytes, as they should be: %s' % (len(body), results['chargen']))


def discard(run, size, seconds, results):
    before = run.stats().get('bulk.discard_bytes', 0)
    # Discard answers nothing: curl waits until its time is up, and the sizes tell.
    got = run.curl('-T', '-', '-H', 'Expect:', '-H', 'Transfer-Encoding:',
                   '-H', 'Content-Length: %d' % size, '-w', '%{size_request}',
                   port=9, path='/x', seconds=seconds, data=pattern(size))
    time.sleep(0.5)
    counted = run.stats().get('bulk.discard_bytes', 0) - before
    sent = got.stdout.decode(errors='replace').strip()
    results['discard'] = counted > 0 and sent == str(counted)
    print('discard: %s bytes sent, %d counted by the image' % (sent, counted))


def both_ways(run, size, seconds, results, beside):
    """A transfer each way, and `beside()` while they go on."""
    threads = [threading.Thread(target=chargen, args=(run, seconds, results)),
               threading.Thread(target=discard, args=(run, size, seconds, results))]
    for thread in threads:
        thread.start()
    beside()
    for thread in threads:
        thread.join()


def load(run, results):
    results['kept'] = requests(run, 3000, 'one connection')
    results['closed'] = requests(run, 1000, 'a connection each', '-H', 'Connection: close')
    results['parallel'] = requests(run, 1500, '12 at once', '-Z', '--parallel-max', '12')
    alone, both = {}, {}
    chargen(run, 10, alone)
    discard(run, 512 * MIB, 25, alone)

    def beside():
        results['beside'] = requests(run, 500, 'beside both')
    both_ways(run, 256 * MIB, 15, both, beside)
    for name in ('chargen', 'discard'):
        results[name], results[name + ' at once'] = alone.get(name), both.get(name)


def flap(run, results):
    said = run.console()
    downs, ups = said.count('link down'), said.count('link up')

    def beside():
        results['down'] = run.wait('link down', 60, downs)
        results['up'] = run.wait('link up', 60, ups)
    both_ways(run, 2047 * MIB, 45, results, beside)
    run.address = address_of(run.console())
    results['served again'] = requests(run, 200, 'afterwards')


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('image', type=pathlib.Path)
    ap.add_argument('mode', choices=('load', 'flap'))
    ap.add_argument('--seconds', type=int, default=150)
    ap.add_argument('--event', action='append', default=[], metavar='SECONDS:ACTION')
    args = ap.parse_args(argv)
    run = Run(args)
    results = {}
    try:
        if not run.wait('ready: vtr.local serving HTTP', 60):
            sys.exit('hv_traffic: the image does not serve; its console:\n' + run.console())
        run.address = address_of(run.console())
        first = run.stats()
        {'load': load, 'flap': flap}[args.mode](run, results)
        last = run.stats()
        for name in sorted(last):
            if name.startswith(SHOWN) and last[name] != first.get(name, 0):
                print('  %s +%d' % (name, last[name] - first.get(name, 0)))
    finally:
        run.process.communicate()  # the VM goes when its time is up
    print('results: %s' % results)
    return 0 if results and all(results.values()) else 1


if __name__ == '__main__':
    sys.exit(main())
