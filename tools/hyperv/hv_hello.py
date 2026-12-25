#!/usr/bin/env python3
"""Boot hello_web_hyperv's VHDX on Hyper-V, and check what hello-web's QEMU test checks.

The Linux clients of hello_qemu_test.py, HTTP/2 and HTTP/3 included, run in a network
namespace against the VM's own address (relay.py). Windows' curl.exe asks for vtr.local and
for the link-local IPv6 address, as a client on this PC would. The address is the one that
this run's console printed, checked as hv_traffic.py does, and nothing is asked once the run
is over.

usage: hv_hello.py IMAGE.vhdx serve|events [--seconds N] [--event SECONDS:ACTION]...
                   [--screens FOLDER] [--silent-max SECONDS] [--failed-max N]
  serve:  each check once, over HTTP/1.1, HTTP/2 and HTTP/3
  events: requests over each of the three and the live log on one connection, beside the
          --event options: how many failed, and the longest time without an answer. For each
          of the three at most --failed-max (5) and --silent-max (15 s), which covers an
          outage of 10 s; a reset of the image takes about 80 s
Exit status: 0 if all of it was right (serve), or if the image answered at the end and
within those limits (events).
"""
import argparse
import json
import pathlib
import re
import subprocess
import sys
import tempfile
import time

HERE = pathlib.Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path[:0] = [str(HERE), str(ROOT / 'tools/netns'), str(ROOT / 'examples/hello-web/tests')]
import h3_fetch  # noqa: E402
import hello_qemu_test as hello  # noqa: E402
import hv_traffic  # noqa: E402
import netns  # noqa: E402
import ntp_peer  # noqa: E402
import relay  # noqa: E402
import self_signed_check  # noqa: E402

NAME = 'vtr'
READY = 'ready: vtr.local serving HTTP'
CHECKS = [('/', 200, 'Hello from vtr!\n'), ('/items/1', 200, '{"id":1,"name":"serve"}'),
          ('/items/9', 404, None)]
# The log's lines that every run has, in the console's words (its colours removed,
# undecorated: examples/hello-web/tests/log_lines.py, an operation's end with its time
# after it, hello.TOOK).
LOG_LINES = (r' I ntp  time from the host: \S+Z, not synchronized$',
             r' I ntp  clock moved from the host\'s time to NTP\'s by ',
             r' I dhcp address 172\.\d+\.\d+\.\d+, DNS server ',
             r' I net  IPv6 address fe80::[0-9a-f:]+$', r' I mdns vtr\.local serving' + hello.TOOK,
             r' I tls  handshake, ALPN h2' + hello.TOOK, r' GET /items/1 HTTP/2 200 ',
             r' GET /items/1 HTTP/3 200 ', r' E http \S+ GET /fail HTTP/1\.1 threw: 500 ')


class Machine:
    """A run, its console as a file, and the fronts that lead to it, one for each address."""

    def __init__(self, args):
        self.args = args
        self.program = relay.build(ROOT / 'build' / 'relay')
        self.run = hv_traffic.Run(args)
        self.fronts = []
        self.console = None

    def follow(self):
        """Waits until the image serves, and leads its address here. The address."""
        # The name is ready on link-local IPv6 before the lease has come.
        if not self.run.wait(READY, 60) or not self.run.wait('\naddress ', 30):
            sys.exit('hv_hello: the image does not serve; its console:\n' + self.run.console())
        address = self.run.address = hv_traffic.address_of(self.run.console())
        folder, = set(self.run.out.iterdir()) - self.run.before
        self.console = open(folder / 'console.txt', encoding='utf-8', errors='replace')
        netns.sh('ip', 'link', 'set', 'lo', 'up')
        netns.sh('ip', 'addr', 'replace', address + '/32', 'dev', 'lo')
        self.lead(address)
        return address

    def lead(self, address, to=None):
        front = relay.Front([str(self.program)], self.args.seconds, address, self.run.alive, to)
        self.fronts.append(front)
        for port in (80, 443):
            front.tcp(port)
        for port in (443, 5353):
            front.udp(port)

    def interface(self, address):
        """The index of Windows' interface to the Default Switch."""
        got = subprocess.run([str(self.program), '5', 'interface', address], cwd=relay.WINDOWS,
                             capture_output=True, text=True, check=True)
        return int(got.stdout)

    def windows_curl(self, url, *options, seconds=10):
        """What curl.exe got from `url`: its exit status, the body, and `-w`'s text."""
        if not self.run.alive():
            sys.exit('hv_hello: the run is over')
        got = subprocess.run(
            [hv_traffic.CURL, '-q', '-sS', '-g', '--noproxy', '*', '--max-time', str(seconds),
             '-w', '\n%{remote_ip} %{http_version}', *options, url],
            cwd=relay.WINDOWS, stdin=subprocess.DEVNULL, capture_output=True, check=False)
        body, _, tail = got.stdout.decode(errors='replace').rpartition('\n')
        return got.returncode, body, tail


def by_name(machine, address, link_local, pin):
    """http and https://vtr.local/ from Windows, whose resolver asks by mDNS: why not, or
    None. Before each, a connection that sends nothing tells whom the name leads to."""
    for scheme, port, options in (('http', 80, []),
                                  ('https', 443, ['-k', '--pinnedpubkey', pin])):
        url = '%s://%s.local/' % (scheme, NAME)
        status, _, tail = machine.windows_curl('telnet://%s.local:%d' % (NAME, port), seconds=2)
        whom = tail.split(' ')[0]
        if whom.split('%')[0] not in (address, link_local):
            return '%s leads to %r (curl %d), not to the image' % (url, whom, status)
        status, body, tail = machine.windows_curl(url, *options)
        if (status, body) != (0, CHECKS[0][2]):
            return '%s: curl %d %r' % (url, status, body)
        print('hv_hello: Windows found %s at %s' % (url, tail))
    return None


def over_link_local(machine, address, link_local, pin):
    """The link-local address, from curl.exe and through HTTP/3's client: why not, or None."""
    index = machine.interface(address)
    for scheme, options in (('http', []), ('https', ['-k', '--pinnedpubkey', pin])):
        url = '%s://[%s%%25%d]/items/1' % (scheme, link_local, index)
        status, body, tail = machine.windows_curl(url, *options)
        if (status, body) != (0, CHECKS[1][2]):
            return '%s: curl %d %r' % (url, status, body)
        print('hv_hello: curl.exe %s: %s' % (url, tail))
    netns.sh('ip', 'addr', 'add', link_local + '/128', 'dev', 'lo', 'nodad')
    machine.lead(link_local + '%lo', '%s%%%d' % (link_local, index))
    answers, why = h3_fetch.fetch(h3_fetch.python(), link_local + '%lo', 443, pin, ['/items/1'])
    if why:
        return 'HTTP/3 over link-local IPv6: ' + why
    print('hv_hello: HTTP/3 over link-local IPv6: %r' % answers)
    return None


def clock(address, tls):
    """/now's time once NTP has set it, against this machine's clock: why not, or None."""
    until = time.monotonic() + 40
    while True:
        status, body = hello.get(address, '/now', tls)
        if status == 200 and '"quality":"synchronized' in body.replace(' ', ''):
            break
        if time.monotonic() > until:
            return 'GET /now: not NTP\'s time after 40 s: %r' % body
        time.sleep(1)
    print('hv_hello: /now %s, /ntp %r' % (body.strip(), hello.get(address, '/ntp', tls)[1][:300]))
    return ntp_peer.time_problem(body)


def plain(text):
    return re.sub('\x1b\\[[0-9;]*m', '', text).replace('\r', '')


def serve(machine, address):
    said = plain(machine.run.console())
    link_local = re.findall(r'^IPv6 address (fe80::[0-9a-f:]+) at', said, re.M)[-1]
    with tempfile.TemporaryDirectory(prefix='vtr-hv-') as folder:
        tls, pem, pin = hello.check_self_signed(address, machine.console, folder, CHECKS)

        def http3():
            announced = [hello.get(address, '/', how, ('Alt-Svc',))[2]['Alt-Svc']
                         for how in (None, tls)]
            return h3_fetch.check_host([address], 443, CHECKS, pem, pin, announced, print)

        def log_lines():
            console = hello.log_lines.undecorated(plain(machine.run.console()))
            missing = [w for w in LOG_LINES if not re.search(w, console, re.M)]
            return 'not logged: %r' % missing if missing else None
        steps = {
            'limits': lambda: hello.check_limits_line(said, True),
            'HTTP/3': http3,
            'DNS-SD': lambda: hello.check_dns_sd(address, NAME, True),
            'failures': lambda: hello.check_fail(address, True),
            'clock': lambda: clock(address, tls),
            'dashboard': lambda: hello.check_dashboard(address, None),
            'dashboard over TLS': lambda: hello.check_dashboard(address, tls),
            'by name': lambda: by_name(machine, address, link_local, pin),
            'link-local': lambda: over_link_local(machine, address, link_local, pin),
            'load over HTTP/2': lambda: self_signed_check.h2_load(address, 443, pem, pin),
            'memory at rest': lambda: hello.check_memory(address),
            'log': log_lines}
        failed = {}
        for name, step in steps.items():
            began = time.monotonic()
            why = step()
            print('%s %s (%.1f s)%s' % ('[ok]' if why is None else '[FAIL]', name,
                                        time.monotonic() - began, '' if why is None else
                                        ': ' + why), flush=True)
            if why is not None:
                failed[name] = why
    return not failed


class Answers:
    """How often each of `kinds` was answered, and its longest time without an answer, from
    `began` on."""

    def __init__(self, kinds, began):
        self.last = dict.fromkeys(kinds, began)
        self.seen = {name: {'good': 0, 'failed': 0, 'silent_s': 0.0} for name in kinds}

    def silence(self, name, now):
        self.seen[name]['silent_s'] = max(self.seen[name]['silent_s'],
                                          round(now - self.last[name], 1))

    def add(self, name, right, now):
        self.seen[name]['good' if right else 'failed'] += 1
        self.silence(name, now)
        if right:
            self.last[name] = now

    def problems(self, now, silent_max, failed_max):
        """What was over a limit by `now`, in words: the silence that goes on counts too."""
        found = []
        for name, seen in self.seen.items():
            self.silence(name, now)
            if seen['good'] == 0:
                found.append('%s: never answered' % name)
            if seen['silent_s'] > silent_max:
                found.append('%s: no answer for %.1f s, over %g' % (name, seen['silent_s'],
                                                                    silent_max))
            if seen['failed'] > failed_max:
                found.append('%s: %d failed, over %d' % (name, seen['failed'], failed_max))
        return found


def events(machine, address):
    """Requests in turn over HTTP/1.1, HTTP/2 and HTTP/3 until 25 s before the end. Whether
    the last of each was answered, and none was over a limit."""
    pin = self_signed_check.identity(plain(machine.run.console()))[1]
    python = h3_fetch.python()

    def curl(*options):
        scheme = 'https' if options else 'http'
        got = subprocess.run(['curl', '-sS', '--max-time', '3', *options,
                              '%s://%s/items/1' % (scheme, machine.run.address)],
                             capture_output=True, text=True, check=False)
        return got.stdout == CHECKS[1][2]
    kinds = {
        'HTTP/1.1': curl,
        'HTTP/2': lambda: curl('--http2', '-k', '--pinnedpubkey', pin),
        'HTTP/3': lambda: h3_fetch.fetch(python, machine.run.address, 443, pin, ['/items/1'],
                                         timeout=5)[1] is None}
    log = subprocess.Popen(['curl', '-sS', '-N', '--max-time', str(machine.args.seconds),
                            'http://%s/log' % address], stdout=subprocess.PIPE, text=True)
    began = time.monotonic()
    answers = Answers(kinds, began)
    right = {}
    while machine.run.alive() and time.monotonic() - began < machine.args.seconds - 25:
        for name, ask in kinds.items():
            right[name] = ask()
            answers.add(name, right[name], time.monotonic())
        again = hv_traffic.address_of(machine.run.console())
        if again != machine.run.address:  # another adapter: the image reset itself
            print('hv_hello: the address is now %s' % again)
            netns.sh('ip', 'addr', 'replace', again + '/32', 'dev', 'lo')
            machine.run.address = again
            machine.lead(again)
        found = self_signed_check.identity(plain(machine.run.console()))
        pin = found[1] if found else pin
        time.sleep(0.3)
    over = answers.problems(time.monotonic(), machine.args.silent_max, machine.args.failed_max)
    print('hv_hello: ' + json.dumps(answers.seen))
    for problem in over:
        print('[FAIL] ' + problem)
    log_open = log.poll() is None
    log.kill()
    text = log.communicate()[0]
    print('hv_hello: the live log, one connection: %d events, %s; its last:\n%s' % (
        text.count('event:'), 'still open' if log_open else 'ended', plain(text)[-300:]))
    return all(right.values()) and not over


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('image', type=pathlib.Path)
    ap.add_argument('mode', choices=('serve', 'events'))
    ap.add_argument('--seconds', type=int, default=150)
    ap.add_argument('--event', action='append', default=[], metavar='SECONDS:ACTION')
    ap.add_argument('--screens', type=pathlib.Path)
    ap.add_argument('--silent-max', type=float, default=15, metavar='SECONDS')
    ap.add_argument('--failed-max', type=int, default=5, metavar='N')
    args = ap.parse_args(argv)
    netns.reexec_in_netns()
    machine = Machine(args)
    good = False
    try:
        good = {'serve': serve, 'events': events}[args.mode](machine, machine.follow())
    finally:
        for front in machine.fronts:
            front.close()
        # The VM goes when its time is up. Its console, the pictures' names, the runner's words.
        print('--- the run\n' + plain(machine.run.process.communicate()[0]))
    return 0 if good else 1


if __name__ == '__main__':
    sys.exit(main())
