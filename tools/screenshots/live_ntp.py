"""Opt-in live capture transport. DNS is resolved once on the host; connected UDP
sockets survive entry into the isolated screenshot namespace. Byte-for-byte relays
there retain each real peer's address and timestamps without changing host routing.
Ordinary tests never create this transport. Each peer has a hard request budget.
"""
import json
import os
import socket
import subprocess
import sys
import threading
import time

ENV = 'VTR_SHOTS_LIVE_NTP'
MAX_REQUESTS = 16
# The client's iburst is 2 s. Leave room for scheduler/network jitter between arrivals.
MIN_INTERVAL = 1.5
MAX_SECONDS = 600
# hello.cpp's web::ntp names (live_net.py's POOL and LOCAL): change all.
POOL, LOCAL = 'pool.ntp.org', 'time.home.arpa'


def resolve(lookup=socket.getaddrinfo):
    """Three distinct pool addresses and the local server's address (IPv4 for TAP)."""
    peers = []
    for name, count in [(LOCAL, 1), (POOL, 3)]:
        answers = lookup(name, 123, socket.AF_INET, socket.SOCK_DGRAM)
        addresses = list(dict.fromkeys(answer[4][0] for answer in answers))
        addresses = [ip for ip in addresses if ip not in [p['address'] for p in peers]]
        if len(addresses) < count:
            raise RuntimeError('%s resolved to %d distinct addresses; need %d' %
                               (name, len(addresses), count))
        peers.extend({'name': name, 'address': ip} for ip in addresses[:count])
    return peers


def by_name(peers):
    """{name: [address, ...]} of PEERS (resolve's), as live_net.check_sources takes them."""
    found = {}
    for peer in peers:
        found.setdefault(peer['name'], []).append(peer['address'])
    return found


def launch(argv, run=subprocess.run):
    """Resolve/open outside the namespace; only the child sends packets, under caps."""
    peers = resolve()
    sockets = []
    try:
        for peer in peers:
            sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
            sockets.append(sock)
            sock.connect((peer['address'], 123))
            peer['fd'] = sock.fileno()
        env = dict(os.environ, **{ENV: json.dumps(peers), 'VTR_IN_NETNS': '1'})
        command = ['unshare', '-Urnm', sys.executable, os.path.abspath(argv[0])] + argv[1:]
        print('screenshots: LIVE NTP, one boot, at most %d requests per peer: %s' %
              (MAX_REQUESTS, ', '.join(p['name'] + '=' + p['address'] for p in peers)),
              flush=True)
        return run(command, env=env, pass_fds=tuple(s.fileno() for s in sockets)).returncode
    finally:
        for sock in sockets:
            sock.close()


class Relay:
    """One real NTP peer, with one outstanding request and no retry of our own."""

    def __init__(self, peer):
        self.peer = peer
        self.upstream = socket.socket(fileno=peer['fd'])
        self.upstream.settimeout(1.5)
        self.local = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.local.bind((peer['address'], 123))
        self.local.settimeout(0.2)
        self.done = threading.Event()
        self.requests = self.responses = self.dropped = 0
        self.started = time.monotonic()
        self.last = float('-inf')
        self.thread = threading.Thread(target=self.serve, daemon=True)
        self.thread.start()

    def allowed(self, now):
        return (self.requests < MAX_REQUESTS and now - self.started < MAX_SECONDS and
                now - self.last >= MIN_INTERVAL)

    def serve(self):
        while not self.done.is_set():
            try:
                data, client = self.local.recvfrom(1024)
            except socket.timeout:
                continue
            except OSError:
                return
            now = time.monotonic()
            # NTP client mode, ordinary 48-byte requests only. Never forward amplification.
            if len(data) != 48 or data[0] & 7 != 3 or not self.allowed(now):
                self.dropped += 1
                continue
            self.last = now
            self.requests += 1
            try:
                self.upstream.send(data)
                answer = self.upstream.recv(1024)
                # Discard stale or unrelated replies rather than attributing them to a poll.
                if len(answer) >= 48 and answer[24:32] == data[40:48]:
                    self.local.sendto(answer, client)
                    self.responses += 1
            except OSError:
                pass

    def close(self):
        self.done.set()
        self.thread.join(timeout=2)
        self.local.close()
        self.upstream.close()

    def report(self):
        return {**{k: self.peer[k] for k in ('name', 'address')},
                'requests': self.requests, 'responses': self.responses,
                'dropped': self.dropped}


class Transport:
    """Install real peer addresses only within the private network namespace."""

    def __init__(self, peers, run=subprocess.run):
        self.relays = []
        try:
            for peer in peers:
                run(['ip', 'addr', 'add', peer['address'] + '/32', 'dev', 'lo'], check=True)
                self.relays.append(Relay(peer))
        except BaseException:
            self.close()
            raise

    def close(self):
        for relay in self.relays:
            relay.close()

    def report(self):
        return [relay.report() for relay in self.relays]


def dns_records(peers):
    return ['--host-record=' + peer['name'] + ',' + peer['address'] for peer in peers]
