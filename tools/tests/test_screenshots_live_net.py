"""tools/screenshots/live_net.py on fixtures: the host's lookups refused or taken, the
forwards and QEMU's -netdev, the sources a capture needs, and the record's redaction; no
DNS, QEMU or network traffic. Mutations: tools/tests/screenshots_mutations.json."""
import importlib.util
from pathlib import Path
import socket
import unittest

_PATH = Path(__file__).resolve().parents[1] / 'screenshots' / 'live_net.py'
_SPEC = importlib.util.spec_from_file_location('vtr_live_net', _PATH)
net = importlib.util.module_from_spec(_SPEC)
_SPEC.loader.exec_module(net)

LAN = '192.168.7.20'  # the local server, a LAN address (RFC 1918)
POOL = ['198.51.100.1', '203.0.113.9', '198.51.100.1']  # a repeat, as resolvers give


def lookup(answers):
    """A getaddrinfo answering ANSWERS ({name: [address, ...]}, an exception for a name
    that fails), checking it is asked for IPv4 NTP."""
    def get(name, port, family, kind):
        assert (port, family, kind) == (123, socket.AF_INET, socket.SOCK_DGRAM)
        found = answers[name]
        if isinstance(found, Exception):
            raise found
        return [(family, kind, 17, '', (ip, port)) for ip in found]
    return get


class ResolveTest(unittest.TestCase):
    def test_both_names_resolve_to_their_distinct_addresses(self):
        found = net.resolve(lookup({net.POOL: POOL, net.LOCAL: [LAN]}))
        self.assertEqual(found, {net.POOL: ['198.51.100.1', '203.0.113.9'], net.LOCAL: [LAN]})

    def test_a_name_that_does_not_resolve_is_refused_naming_it(self):
        failed = socket.gaierror(socket.EAI_NONAME, 'Name or service not known')
        with self.assertRaisesRegex(RuntimeError, r'first: time\.home\.arpa \(.*not known'):
            net.resolve(lookup({net.POOL: POOL, net.LOCAL: failed}))
        with self.assertRaisesRegex(RuntimeError, r'first: pool\.ntp\.org \('):
            net.resolve(lookup({net.POOL: failed, net.LOCAL: [LAN]}))

    def test_a_name_with_no_address_is_refused(self):
        with self.assertRaisesRegex(RuntimeError, r'time\.home\.arpa \(no address\)'):
            net.resolve(lookup({net.POOL: POOL, net.LOCAL: []}))

    def test_both_failures_are_named_at_once(self):
        with self.assertRaisesRegex(RuntimeError, r'pool\.ntp\.org \(no address\), '
                                    r'time\.home\.arpa \(no address\)'):
            net.resolve(lookup({net.POOL: [], net.LOCAL: []}))

    def test_the_names_are_hello_cpp_s(self):
        source = (Path(__file__).resolve().parents[2] / 'examples' / 'hello-web' /
                  'hello.cpp').read_text()
        self.assertIn('web::ntp("%s", {.local = "%s"})' % (net.POOL, net.LOCAL), source)


class ForwardTest(unittest.TestCase):
    def test_each_driven_port_gets_a_host_port_of_its_kind(self):
        picks = iter([18080, 18443, 18444])
        asked = []

        def pick(kind):
            asked.append(kind)
            return next(picks)
        self.assertEqual(net.ports(pick), {('tcp', 80): 18080, ('tcp', 443): 18443,
                                           ('udp', 443): 18444})
        self.assertEqual(asked, ['tcp', 'tcp', 'udp'])

    def test_a_host_port_picked_twice_is_refused(self):
        with self.assertRaisesRegex(RuntimeError, 'picked twice'):
            net.ports(lambda kind: 18080)

    def test_a_free_port_is_one_the_kernel_gave(self):
        for kind in ('tcp', 'udp'):
            port = net.free_port(kind)
            self.assertTrue(1024 <= port <= 65535, port)

    def test_the_netdev_is_the_user_mode_network_forwarding_the_loopback(self):
        forwarded = {('tcp', 80): 18080, ('tcp', 443): 18443, ('udp', 443): 18444}
        self.assertEqual(net.netdev(forwarded),
                         'user,id=n0,hostfwd=tcp:127.0.0.1:18080-:80,'
                         'hostfwd=tcp:127.0.0.1:18443-:443,hostfwd=udp:127.0.0.1:18444-:443')

    def test_the_guest_is_reached_at_its_forwards_or_at_its_own_address(self):
        forwarded = {('tcp', 80): 18080, ('tcp', 443): 18443, ('udp', 443): 18444}
        self.assertEqual(net.reach('10.0.2.15', forwarded), ('127.0.0.1', 18080, 18443, 18444))
        self.assertEqual(net.reach('192.168.100.50', None), ('192.168.100.50', 80, 443, 443))


def source(server, accepted):
    return {'server': server + ':123', 'state': 'combined', 'accepted': accepted}


class SourcesTest(unittest.TestCase):
    RESOLVED = {net.POOL: ['198.51.100.1'], net.LOCAL: [LAN]}

    def check(self, *sources):
        net.check_sources({'sources': list(sources)}, self.RESOLVED)

    def test_the_local_server_and_two_pool_sources_are_enough(self):
        self.check(source(LAN, 3), source('198.51.100.1', 2), source('203.0.113.9', 1))

    def test_no_accepted_local_reply_is_refused(self):
        with self.assertRaisesRegex(RuntimeError, r'accepted time\.home\.arpa reply'):
            self.check(source(LAN, 0), source('198.51.100.1', 2), source('203.0.113.9', 1))
        with self.assertRaisesRegex(RuntimeError, r'accepted time\.home\.arpa reply'):
            self.check(source('198.51.100.1', 2), source('203.0.113.9', 1),
                       source('203.0.113.10', 1))

    def test_one_pool_source_is_refused_and_the_local_one_is_not_counted_as_the_pool(self):
        with self.assertRaisesRegex(RuntimeError, 'from 2 pool sources, got 1'):
            self.check(source(LAN, 3), source('198.51.100.1', 2), source('203.0.113.9', 0))

    def test_a_source_without_an_accepted_count_is_not_accepted(self):
        with self.assertRaisesRegex(RuntimeError, 'got 1'):
            self.check(source(LAN, 3), source('198.51.100.1', 2),
                       {'server': '203.0.113.9:123', 'state': 'unfit'})


class RecordTest(unittest.TestCase):
    def test_lan_addresses_are_redacted_and_others_kept(self):
        record = {'server': LAN + ':123', 'also': ['10.1.2.3', 'fd01::3', 'fec0:1::5',
                                                   '172.31.0.1'],
                  'scoped': '[fe80::1]:123', 'public': ['172.32.0.1', '11.0.0.1'],
                  'pool': '198.51.100.1:123', 'six': '2001:db8::1', 'guest': '10.0.2.15',
                  'site': 'fec0::4021:be52:2a8b:1ef4', 'time': '2026-12-25T20:04:26.769Z',
                  'n': 3, 'when': '20:04:19.07'}
        self.assertTrue(net.redact(record) == {
            'server': 'a LAN address:123', 'also': ['a LAN address'] * 4,
            'scoped': 'a LAN address:123', 'public': ['172.32.0.1', '11.0.0.1'],
            'pool': '198.51.100.1:123', 'six': '2001:db8::1', 'guest': '10.0.2.15',
            'site': 'fec0::4021:be52:2a8b:1ef4', 'time': '2026-12-25T20:04:26.769Z',
            'n': 3, 'when': '20:04:19.07'})

    def test_the_audit_names_the_mode_and_keeps_no_lan_address(self):
        ntp = {'sources': [source(LAN, 3), source('198.51.100.1', 2)]}
        record = net.audit({net.POOL: ['198.51.100.1'], net.LOCAL: [LAN]}, ntp, 'T')
        self.assertEqual(record['mode'], 'live-net')
        self.assertEqual(record['captured_utc'], 'T')
        self.assertIn('user-mode', record['network'])
        self.assertEqual(record['host_resolved'],
                         {net.POOL: ['198.51.100.1'], net.LOCAL: ['a LAN address']})
        self.assertEqual([s['server'] for s in record['ntp']['sources']],
                         ['a LAN address:123', '198.51.100.1:123'])
        self.assertNotIn(LAN, repr(record))

    def test_each_mode_has_its_note_and_retake_command(self):
        self.assertIn('--live-net`.', net.capture_note('live-net'))
        self.assertIn('no lab, relay or added delay', net.capture_note('live-net'))
        self.assertIn('--lan-tap` IFACE.', net.capture_note('lan-tap'))
        self.assertIn('--live-ntp`.', net.capture_note('live-ntp'))


if __name__ == '__main__':
    unittest.main()
