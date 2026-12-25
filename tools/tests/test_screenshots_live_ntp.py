"""Live capture policy on fixtures: no DNS, production traffic or namespace changes."""
import importlib.util
from pathlib import Path
import socket
import threading
import unittest
from unittest import mock

_PATH = Path(__file__).resolve().parents[1] / 'screenshots' / 'live_ntp.py'
_SPEC = importlib.util.spec_from_file_location('vtr_live_ntp', _PATH)
live = importlib.util.module_from_spec(_SPEC)
_SPEC.loader.exec_module(live)


def lookup(name, port, family, kind):
    assert (port, family, kind) == (123, socket.AF_INET, socket.SOCK_DGRAM)
    addresses = ['192.0.2.1'] if name == 'time.home.arpa' else [
        '192.0.2.1', '198.51.100.1', '198.51.100.1', '198.51.100.2', '198.51.100.3']
    return [(family, kind, 17, '', (ip, port)) for ip in addresses]


class DiscoveryTest(unittest.TestCase):
    def test_resolves_each_name_once_and_keeps_independent_sources(self):
        calls = mock.Mock(side_effect=lookup)
        peers = live.resolve(calls)
        self.assertEqual(calls.call_count, 2)
        self.assertEqual([p['address'] for p in peers], [
            '192.0.2.1', '198.51.100.1', '198.51.100.2', '198.51.100.3'])
        self.assertEqual(live.dns_records(peers), [
            '--host-record=time.home.arpa,192.0.2.1',
            '--host-record=pool.ntp.org,198.51.100.1',
            '--host-record=pool.ntp.org,198.51.100.2',
            '--host-record=pool.ntp.org,198.51.100.3'])

    def test_peers_by_name_keep_their_order(self):
        self.assertEqual(live.by_name(live.resolve(lookup)), {
            'time.home.arpa': ['192.0.2.1'],
            'pool.ntp.org': ['198.51.100.1', '198.51.100.2', '198.51.100.3']})

    def test_refuses_insufficient_pool_instead_of_claiming_an_ensemble(self):
        with self.assertRaisesRegex(RuntimeError, 'need 3'):
            live.resolve(lambda *a: lookup('time.home.arpa', *a[1:]))


class BudgetTest(unittest.TestCase):
    def relay(self):
        relay = live.Relay.__new__(live.Relay)
        relay.requests = 0
        relay.started = 100
        relay.last = 100
        return relay

    def test_spacing_and_total_and_lifetime_are_all_bounded(self):
        relay = self.relay()
        self.assertFalse(relay.allowed(100 + live.MIN_INTERVAL - 0.001))
        self.assertTrue(relay.allowed(100 + live.MIN_INTERVAL))
        relay.requests = live.MAX_REQUESTS
        self.assertFalse(relay.allowed(200))
        relay.requests = 0
        self.assertFalse(relay.allowed(100 + live.MAX_SECONDS))

    def test_normal_two_second_burst_tolerates_arrival_jitter(self):
        relay = self.relay()
        self.assertTrue(relay.allowed(101.95))

    def test_launch_passes_only_connected_sockets_and_closes_them(self):
        peers = live.resolve(lookup)
        sockets = [mock.Mock() for _ in peers]
        for i, sock in enumerate(sockets):
            sock.fileno.return_value = 30 + i
        run = mock.Mock(return_value=mock.Mock(returncode=7))
        with mock.patch.object(live, 'resolve', return_value=peers), \
                mock.patch.object(live.socket, 'socket', side_effect=sockets):
            self.assertEqual(live.launch(['/tmp/capture.py', '--live-ntp'], run), 7)
        command = run.call_args.args[0]
        self.assertEqual(command[:2], ['unshare', '-Urnm'])
        self.assertEqual(run.call_args.kwargs['pass_fds'], (30, 31, 32, 33))
        for sock, peer in zip(sockets, peers):
            sock.connect.assert_called_once_with((peer['address'], 123))
            sock.send.assert_not_called()
            sock.close.assert_called_once()

    def exchange(self, request, response):
        relay = self.relay()
        relay.done = threading.Event()
        relay.responses = relay.dropped = 0
        relay.local = mock.Mock()
        relay.upstream = mock.Mock()
        client = ('192.0.2.20', 4567)
        relay.local.recvfrom.side_effect = [(request, client), OSError()]
        relay.upstream.recv.return_value = response
        with mock.patch.object(live.time, 'monotonic', return_value=200):
            relay.serve()
        return relay, client

    def test_forwards_unchanged_packets_and_matches_request_nonce(self):
        request = bytes([0x23]) + bytes(39) + b'12345678'
        response = bytes([0x24]) + bytes(23) + b'12345678' + bytes(16)
        relay, client = self.exchange(request, response)
        relay.upstream.send.assert_called_once_with(request)
        relay.local.sendto.assert_called_once_with(response, client)
        self.assertEqual((relay.requests, relay.responses), (1, 1))

    def test_invalid_request_and_stale_reply_are_not_forwarded(self):
        response = bytes(48)
        for request in (bytes(47), bytes([0x24]) + bytes(47)):
            relay, _ = self.exchange(request, response)
            relay.upstream.send.assert_not_called()
            self.assertEqual(relay.dropped, 1)
        request = bytes([0x23]) + bytes(39) + b'12345678'
        relay, _ = self.exchange(request, response)
        relay.local.sendto.assert_not_called()
        self.assertEqual(relay.responses, 0)


if __name__ == '__main__':
    unittest.main()
