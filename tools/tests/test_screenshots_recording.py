"""tools/screenshots/recording.py: the traffic that ends the recording, the refusal of a public
address of the connection it was taken on, and docs/README.md of a run that took the recording
alone; on fixtures, no QEMU. Mutations: tools/tests/screenshots_mutations.json."""
import importlib.util
import json
from pathlib import Path
from types import SimpleNamespace
import unittest

_PATH = Path(__file__).resolve().parents[1] / 'screenshots' / 'recording.py'
_SPEC = importlib.util.spec_from_file_location('vtr_recording', _PATH)
recording = importlib.util.module_from_spec(_SPEC)
_SPEC.loader.exec_module(recording)


class Client:
    """Says to SEEN which of its operations was called."""

    def __init__(self, name, seen):
        self.name, self.seen = name, seen

    def __getattr__(self, what):
        return lambda *args: self.seen.append((self.name, what) + args)


class FinaleTest(unittest.TestCase):
    def test_the_connections_are_open_until_the_with_ends(self):
        seen = []
        h1, h1s, h2, h3 = (Client(name, seen) for name in ('h1', 'h1s', 'h2', 'h3'))

        def drive(traffic, *requests, pause, h1s_request, hold):
            self.assertIs(traffic, recording.FINALE)
            for request in (*requests, h1s_request, hold):
                request('x')
            pause()
        with recording.finale(drive, h1, h1s, h2, h3, lambda: seen.append('pause')):
            seen.append('inside')
        self.assertEqual(seen[:7], [
            ('h1', 'request', 'x'), ('h2', 'requests', 'x'), ('h3', 'requests', 'x'),
            ('h1s', 'request', 'x'), ('h2', 'hold', 'x'), 'pause', 'inside'])
        self.assertEqual(set(seen[7:]), {('h1', 'close'), ('h1s', 'close'), ('h2', 'close')})

    def test_the_web_zone_has_a_row_for_each_line(self):
        requests = sum(len(what) if isinstance(what, list) else 1
                       for _, what in recording.FINALE)
        handshakes = len({'h1s', 'h2', 'h3'} & {kind for kind, _ in recording.FINALE})
        self.assertEqual((requests, handshakes), (7, 3))  # ten rows, all of the zone


class AddressTest(unittest.TestCase):
    """The public addresses here are any: they are parsed, and nothing is sent to them. (The
    blocks kept for examples are not global, so they cannot stand for one.)"""

    def refused(self, text, own=()):
        with self.assertRaisesRegex(RuntimeError, 'public address of this connection') as seen:
            recording.check_addresses([text], list(own))
        for address in own:
            self.assertNotIn(address, str(seen.exception))

    def test_an_address_of_this_machine_is_refused(self):
        for text in ('GET / from 9.9.9.9', 'from 9.9.9.9:4242 took', '"9.9.9.9"', '9.9.9.9.'):
            with self.subTest(text):
                self.refused(text, ['9.9.9.9'])
        self.refused('from [2620:fe::9]:443', ['2620:fe::fe'])  # the same /64

    def test_the_guests_own_ipv6_network_is_refused(self):
        self.refused('ipv6 IPv6 address 2620:fe:0:1::5 (SLAAC)')

    def test_local_addresses_and_public_servers_may_be_shown(self):
        recording.check_addresses(
            ['IPv6 address fec0::5054:ff:fe12:3456, IPv6 address fe80::1, 07:21:03.123 I http '
             '10.0.2.2 GET /items/1', 'A time.home.arpa → 192.168.7.20; 9.9.9.10 selected; '
             '2620:fe:0:1::9', '{"server": "9.9.9.10:123"}'],
            ['127.0.0.1', '172.20.1.2', '9.9.9.9', '2620:fe::9', 'fe80::1', '::1'])
        # The machine's own private address, too.
        recording.check_addresses(['from 172.20.1.2'], ['172.20.1.2'])

    def test_the_interfaces_addresses_are_ips(self):
        said = json.dumps([{'addr_info': [{'local': '127.0.0.1'}, {}]}, {},
                           {'addr_info': [{'local': 'fe80::1'}, {'local': '9.9.9.9'}]}])
        run = SimpleNamespace(stdout=said)
        self.assertEqual(recording.host_addresses(lambda command, **_: run),
                         ['127.0.0.1', 'fe80::1', '9.9.9.9'])


HEAD = ('# hello-web screenshots\n\nTaken by `x` on %s, from hello_web on kvm-x86_64 built at '
        '%s: the display.\n\n')
ERRORS = 'The two pictures of the error page were taken again on 2026-02-02.'
OLD = (HEAD % ('2026-01-01', 'commit aaa') +
       '- `log.gif` (1 bytes): The log.\n- `error-page.png` (2 bytes): An error.\n'
       '- `board.png` (3 bytes): A board.\n\nCapture timing: old.\n\n' + ERRORS + '\n')
OTHERS = ['error-page.png', 'board.png']


def new(day, commit):
    return HEAD % (day, commit) + '- `log.gif` (9 bytes): The log.\n\nCapture timing: new.\n'


class KeepOthersTest(unittest.TestCase):
    WANTED = ('- `log.gif` (9 bytes): The log.\n- `error-page.png` (2 bytes): An error.\n'
              '- `board.png` (3 bytes): A board.\n\nCapture timing: new.\n\n'
              'Not of the run above: `board.png`, taken on 2026-01-01, from hello_web on '
              'kvm-x86_64 built at commit aaa.\n\n' + ERRORS + '\n')

    def test_the_others_keep_their_captions_day_and_build(self):
        text = recording.keep_others(new('2026-03-03', 'commit bbb'), OLD, OTHERS)
        self.assertEqual(text, HEAD % ('2026-03-03', 'commit bbb') + self.WANTED)
        # Again: still of the first run, not of the last that took the recording.
        text = recording.keep_others(new('2026-04-04', 'commit ccc'), text, OTHERS)
        self.assertEqual(text, HEAD % ('2026-04-04', 'commit ccc') + self.WANTED)

    def test_without_a_retake_of_the_error_pages_they_are_of_that_run_too(self):
        old = OLD.replace('\n' + ERRORS + '\n', '')
        text = recording.keep_others(new('2026-03-03', 'commit bbb'), old, OTHERS)
        self.assertIn('Not of the run above: `error-page.png`, `board.png`, taken on '
                      '2026-01-01', text)

    def test_a_readme_without_a_picture_or_its_origin_is_refused(self):
        for old, why in ((OLD.replace('board.png', 'b.png'), 'no caption of board.png'),
                         (OLD.replace('built at', 'of'), 'does not say when')):
            with self.subTest(why), self.assertRaisesRegex(RuntimeError, why):
                recording.keep_others(new('2026-03-03', 'commit bbb'), old, OTHERS)


if __name__ == '__main__':
    unittest.main()
