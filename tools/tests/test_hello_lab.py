"""examples/hello-web/tests/hello_lab.py and what it takes from tools/test-runner/qemu_run.py
and ntp_peer.py: the options, the lab's servers, the console and its waits, the monitor; and
which scenario hello_qemu_test.py runs; dhcp_watch.py's reading of tap0's frames and the
DISCOVER that hello_qemu_test.py starts dnsmasq before. No QEMU, no namespace. Mutations:
tools/tests/hello_lab_mutations.json."""
import contextlib
import io
import os
from pathlib import Path
import re
import shlex
import socket
import sys
import tempfile
import threading
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[2]
TESTS = ROOT / 'examples' / 'hello-web' / 'tests'
sys.path.insert(0, str(TESTS))
import dhcp_watch  # noqa: E402
import hello_lab  # noqa: E402
import hello_qemu_test as hello  # noqa: E402
import events_qemu_test as events  # noqa: E402
import ntp_peer  # noqa: E402
import qemu_run  # noqa: E402

SCRIPTS = ('hello_qemu_test', 'link_local_qemu_test', 'serial_stall_qemu_test',
           'events_qemu_test')
# The CMake variables of those registrations that hold an option when the build has its feature.
OPTION_VARIABLES = {'${hello_async_frames}': '--async-frames'}


class Clock:
    """Time that only sleep() moves; `at` holds {time: action}, each run once it is due."""

    def __init__(self, at=()):
        self.now = 100.0
        self.at = sorted(dict(at).items())

    def __call__(self):
        return self.now

    def sleep(self, seconds):
        self.now += seconds
        while self.at and self.at[0][0] <= self.now - 100.0:
            self.at.pop(0)[1]()


def parsed(*words):
    return hello_lab.arguments('doc').parse_args(['image.img', *words])


def refused(parse, *words):
    """What the parser says on stderr when it refuses WORDS, or None when it takes them."""
    said = io.StringIO()
    with contextlib.redirect_stderr(said):
        try:
            parse(*words)
        except SystemExit:
            return said.getvalue()
    return None


class OptionsTest(unittest.TestCase):
    def test_rtc_takes_a_reason_for_no_clock_or_a_date(self):
        self.assertIsNone(parsed().rtc)
        self.assertEqual(parsed('--rtc', 'none:no time service').rtc,
                         ('none', 'no time service'))
        self.assertEqual(parsed('--rtc', '2000-01-01').rtc, ('date', '2000-01-01'))

    def test_rtc_refuses_what_is_neither(self):
        for value in ('none', 'none:', '2000-1-1', '2000-01-01x', 'yesterday'):
            with self.subTest(value=value):
                self.assertIn('neither none:WHY nor a date', refused(parsed, '--rtc', value))

    def test_expected_texts_add_up_and_the_absent_ones_are_named(self):
        expected = parsed('--expect', 'a line', '--expect', 'another').expect
        self.assertEqual(hello_lab.missing_texts(expected, 'x\na line\n'), ['another'])
        self.assertEqual(hello_lab.missing_texts(expected, 'another\na line\n'), [])

    def test_every_registered_command_line_is_taken(self):
        """The options CMake passes to each script, from the registrations themselves."""
        seen = set()
        for cmake in ('examples/hello-web/CMakeLists.txt',
                      'platforms/hyperv-x86_64/CMakeLists.txt'):
            text = re.sub(r'#.*', '', (ROOT / cmake).read_text())
            for script, words in re.findall(r'/(%s)\.py([^)]*)\)' % '|'.join(SCRIPTS), text):
                # A variable that holds an option, or none, stands for that option; any
                # other for a value.
                words = [OPTION_VARIABLES.get(word) or
                         re.sub(r'\$\{[^}]*\}|\$<[^>]*>', 'x86_64', word)
                         for word in shlex.split(words)]
                if '--arch' in words:
                    words[words.index('--arch') + 1] = 'x86_64'
                parser = {'hello_qemu_test': hello.parse_args,
                          'events_qemu_test': events.parse_args}.get(script)
                with self.subTest(script=script, words=words):
                    if parser:
                        with mock.patch.object(sys, 'argv', [script] + words):
                            self.assertIsNone(refused(parser))
                    else:
                        self.assertIsNone(refused(
                            lambda *w: hello_lab.arguments('doc').parse_args(w), *words))
                seen.add(script)
        self.assertEqual(seen, set(SCRIPTS))


class ScenarioTest(unittest.TestCase):
    def scenario(self, *words):
        with mock.patch.object(sys, 'argv', ['hello_qemu_test.py', 'image.img', *words]):
            return hello.scenario_of(hello.parse_args())

    def test_each_option_runs_its_scenario(self):
        for words, scenario in (
                ([], hello.scenario_whole),
                (['--rtc', 'none:why'], hello.scenario_whole),
                (['--rtc', '2000-01-01'], hello.scenario_before_lease),
                (['--mdns', 'vtr', '--https', '--mdns-conflict'], hello.scenario_mdns_conflict),
                (['--ipv6', '--dns6-only'], hello.scenario_dns6_only),
                (['--ipv6', '--dns6-late'], hello.scenario_dns6_late),
                (['--dns4-only'], hello.scenario_dns4_only)):
            with self.subTest(words=words):
                self.assertIs(self.scenario(*words), scenario)


class ServersTest(unittest.TestCase):
    """Lab over stand-ins for the namespace and its servers."""

    def setUp(self):
        self.started = []
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)

        def dnsmasq(interface, **options):
            server = mock.Mock(options=options)
            server.read_log.return_value = 'log of dnsmasq %d\n' % len(self.started)
            self.started.append(server)
            return server

        for target, name, value in (
                (hello_lab.netns, 'reexec_in_netns', mock.DEFAULT),
                (hello_lab.netns, 'setup_tap', mock.DEFAULT),
                (hello_lab.netns, 'sh', mock.DEFAULT),
                (hello_lab.netns, 'Dnsmasq', dnsmasq),
                (hello_lab.ntp_peer, 'own_run_chrony', mock.DEFAULT),
                (hello_lab.ntp_peer, 'Chronyd', mock.DEFAULT),
                (hello_lab.run_dir, 'make', lambda name: self.tmp.name)):
            patcher = mock.patch.object(target, name, value)
            patcher.start()
            self.addCleanup(patcher.stop)

    def options(self, lab, **start):
        lab.start_dnsmasq(**start)
        return self.started[-1].options['extra']

    def test_only_a_server_with_dhcpv6_pings_an_address_before_it_offers_it(self):
        self.assertIn('--no-ping', self.options(hello_lab.Lab()))
        self.assertIn('--no-ping', self.options(hello_lab.Lab(ipv6=True), ipv6=False))
        self.assertNotIn('--no-ping', self.options(hello_lab.Lab(ipv6=True)))

    def test_an_ipv4_lab_pings_too_when_asked(self):
        self.assertNotIn('--no-ping', self.options(hello_lab.Lab(), ping=True))
        self.assertNotIn('--no-ping', self.options(hello_lab.Lab(ipv6=True), ping=True))
        self.assertIn('--no-ping', self.options(hello_lab.Lab(), ping=False))

    def test_dhcpv4_is_ignored_only_when_no_lease_is_asked(self):
        ignore = '--dhcp-ignore=tag:!known'
        self.assertNotIn(ignore, self.options(hello_lab.Lab(ipv6=True)))
        options = self.options(hello_lab.Lab(ipv6=True), lease=False)
        self.assertIn(ignore, options)
        self.assertIn('--enable-ra', options)  # the RAs still go out

    def test_the_lease_names_a_dns_server_unless_told_not_to(self):
        self.assertIn('--dhcp-option=option:dns-server,192.168.100.1',
                      self.options(hello_lab.Lab()))
        self.assertIn('--dhcp-option=option:dns-server',
                      self.options(hello_lab.Lab(lease_dns=False)))

    def test_ras_are_only_for_an_ipv6_lab_that_starts_them(self):
        self.assertNotIn('--enable-ra', self.options(hello_lab.Lab()))
        self.assertIn('--enable-ra', self.options(hello_lab.Lab(ipv6=True)))
        self.assertNotIn('--enable-ra', self.options(hello_lab.Lab(ipv6=True), ipv6=False))

    def test_a_second_server_replaces_the_first_and_both_logs_stay(self):
        lab = hello_lab.Lab(ipv6=True)
        lab.start_dnsmasq(ipv6=False)
        lab.start_dnsmasq()
        self.started[0].stop.assert_called_once_with()
        self.started[1].stop.assert_not_called()
        self.assertEqual(lab.dnsmasq_log(), 'log of dnsmasq 0\nlog of dnsmasq 1\n')
        lab.stop()
        self.started[1].stop.assert_called_once_with()
        lab.peer.stop.assert_called_once_with()
        self.assertEqual(lab.dnsmasq_log(), 'log of dnsmasq 0\nlog of dnsmasq 1\n')

    def wait_first_ra(self, at):
        """wait_first_ra() with an RA logged AT seconds: (its answer, seconds it took)."""
        lab = hello_lab.Lab(ipv6=True)
        lab.start_dnsmasq()
        log = self.started[-1].read_log

        def sent():
            log.return_value = 'dnsmasq-dhcp: RTR-ADVERT(tap0) fd00:76:74::\n'

        clock = Clock({at: sent})
        with mock.patch.multiple(hello_lab.time, monotonic=clock, sleep=clock.sleep):
            return lab.wait_first_ra(), clock.now - 100.0

    def test_the_first_ra_is_waited_for_and_not_longer(self):
        came, took = self.wait_first_ra(4.0)
        self.assertTrue(came)
        self.assertLess(took, 4.2)

    def test_the_wait_for_an_ra_has_a_bound(self):
        came, took = self.wait_first_ra(60.0)
        self.assertFalse(came)
        self.assertLess(took, hello_lab.FIRST_RA_S + 1)

    def test_the_console_is_in_the_file_asked_for_and_its_path_is_said(self):
        lab = hello_lab.Lab()
        kept = os.path.join(self.tmp.name, 'kept.log')
        Path(kept).write_text('an older run\n')
        for asked, path in ((kept, kept), (None, os.path.join(self.tmp.name, 'console.log'))):
            said = io.StringIO()
            with self.subTest(asked=asked), contextlib.redirect_stdout(said), \
                    lab.console(asked) as out:
                os.write(out.fileno(), b'from the guest\n')
                self.assertEqual(Path(path).read_text(), 'from the guest\n')
                self.assertEqual(said.getvalue(), 'hello_lab: the console is in %s\n' % path)

    def test_a_pass_removes_the_labs_directory_only(self):
        lab = hello_lab.Lab()
        lab.tmp = os.path.join(self.tmp.name, 'lab')
        os.mkdir(lab.tmp)
        kept = os.path.join(self.tmp.name, 'kept.log')
        with contextlib.redirect_stdout(io.StringIO()):
            lab.console(kept).close()
        lab.done()
        self.assertEqual(os.listdir(self.tmp.name), ['kept.log'])


class CommandTest(unittest.TestCase):
    def command(self, **options):
        with tempfile.TemporaryDirectory() as tmp, \
                mock.patch.object(hello_lab.shutil, 'copy'), \
                mock.patch.object(hello_lab.qemu_run, 'qemu_binary', lambda name: name):
            return [word.replace(tmp, 'TMP')
                    for word in hello_lab.boot_command('image.img', 'x86_64', tmp, **options)]

    def test_the_monitor_is_there_for_a_display_or_when_asked(self):
        monitor = 'unix:TMP/monitor,server=on,wait=off'
        self.assertNotIn(monitor, self.command())
        self.assertIn(monitor, self.command(monitor=True))
        self.assertIn(monitor, self.command(display='VGA'))

    def test_the_rtc_starts_at_the_date_given(self):
        self.assertNotIn('-rtc', self.command())
        command = self.command(rtc='2000-01-01')
        self.assertEqual(command[command.index('-rtc') + 1], 'base=2000-01-01')

    def test_the_cpu_is_the_one_given_or_the_fullest_there_is(self):
        command = self.command(cpu='host,hv-time')
        self.assertEqual(command[command.index('-cpu') + 1], 'host,hv-time')
        self.assertEqual(hello_lab.cpu_model('x86_64'), 'host')
        self.assertEqual(hello_lab.cpu_model('aarch64'), 'max')


class ConsoleTest(unittest.TestCase):
    def setUp(self):
        self.out = qemu_run.output_file()
        self.addCleanup(self.out.close)

    def write(self, text):
        os.write(self.out.fileno(), text.encode())

    def wait(self, clock, *args, **options):
        with mock.patch.multiple(hello_lab.time, monotonic=clock, sleep=clock.sleep):
            return hello_lab.wait_console(self.out, *args, **options)

    def test_plain_drops_the_colours_only(self):
        self.write('\x1b[31mred\x1b[0m [0m]\r\n')
        self.assertEqual(hello_lab.plain(self.out), 'red [0m]\n')

    def test_a_line_is_found_once_it_is_there(self):
        clock = Clock({2.0: lambda: self.write('first\n\x1b[32mready\x1b[0m at 7\n')})
        self.assertEqual(self.wait(clock, r'^ready at (\d)$', 10).group(1), '7')
        self.assertLess(clock.now, 102.2)

    def test_a_line_that_never_comes_ends_the_wait_at_its_bound(self):
        clock = Clock()
        self.assertIsNone(self.wait(clock, 'ready', 10))
        self.assertLess(clock.now, 110.3)

    def test_the_guests_end_ends_the_wait_and_its_last_words_are_read(self):
        guest = mock.Mock()
        guest.poll.return_value = 0
        clock = Clock()
        self.assertIsNone(self.wait(clock, 'ready', 10, guest=guest))
        self.assertEqual(clock.now, 100.0)
        # What it wrote just before it ended is found.
        guest.poll.side_effect = lambda: self.write('ready\n') or 0
        self.assertTrue(self.wait(clock, 'ready', 10, guest=guest))

    def test_wait_for_names_what_did_not_come(self):
        clock = Clock()
        guest = mock.Mock()
        guest.poll.return_value = None
        with mock.patch.multiple(hello_lab.time, monotonic=clock, sleep=clock.sleep), \
                self.assertRaisesRegex(RuntimeError, 'no lease on the console'):
            hello_lab.wait_for(self.out, guest, 'address', clock.now + 3, 'lease')
        self.assertLess(clock.now, 103.3)


class QuietTest(unittest.TestCase):
    def console(self, growth):
        """(what reads the console, its clock), the console growing at each of GROWTH."""
        text = []
        clock = Clock({at: lambda at=at: text.append('%s\n' % at) for at in growth})
        return (lambda: ''.join(text)), clock, text

    def test_quiet_counts_from_the_last_change(self):
        read, clock, _ = self.console([0.5, 1.2, 1.9])
        self.assertEqual(qemu_run.wait_quiet(read, 1.0, 20.0, clock, clock.sleep),
                         '0.5\n1.2\n1.9\n')
        self.assertGreaterEqual(clock.now, 102.9 - 1e-6)
        self.assertLess(clock.now, 103.2)

    def test_a_console_that_never_stops_ends_at_the_bound(self):
        read, clock, _ = self.console([i / 2 for i in range(1, 100)])
        self.assertIsNone(qemu_run.wait_quiet(read, 1.0, 5.0, clock, clock.sleep))
        self.assertLess(clock.now, 105.3)

    def test_a_picture_taken_while_a_line_came_is_taken_again(self):
        read, clock, text = self.console([])
        dumps = []

        def dump():
            dumps.append(clock.now)
            if len(dumps) == 1:
                text.append('a line during the dump\n')

        self.assertEqual(qemu_run.screendump_when_quiet(read, dump, 1.2, 12.0, clock,
                                                        clock.sleep),
                         'a line during the dump\n')
        self.assertEqual(len(dumps), 2)
        self.assertGreaterEqual(dumps[1] - dumps[0], 1.2 - 1e-6)

    def test_pictures_stop_at_the_bound(self):
        read, clock, text = self.console([])
        dumps = []

        def dump():
            dumps.append(clock.now)
            text.append('a line during every dump\n')
            self.assertLess(len(dumps), 50)

        self.assertIsNone(qemu_run.screendump_when_quiet(read, dump, 1.2, 12.0, clock,
                                                         clock.sleep))
        self.assertLess(clock.now, 112.3)


class MonitorTest(unittest.TestCase):
    def serve(self, *answers):
        """A monitor in a directory of its own that greets, then answers with ANSWERS and
        closes: (the directory, what it was sent)."""
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        listener = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        listener.bind(os.path.join(tmp.name, 'monitor'))
        listener.listen(1)
        sent = []

        def run():
            peer, _ = listener.accept()
            with peer, listener:
                peer.settimeout(10)
                peer.sendall(b'QEMU 11 monitor\r\n(qemu) ')
                sent.append(peer.recv(4096))
                peer.settimeout(0.1)
                for answer in answers:
                    # A caller that left before the whole answer shows as an end here.
                    with contextlib.suppress(TimeoutError):
                        sent.append(peer.recv(4096))
                        return
                    peer.sendall(answer)

        thread = threading.Thread(target=run, daemon=True)
        thread.start()
        self.addCleanup(thread.join, 10)
        self.served = thread
        return tmp.name, sent

    def test_a_command_is_sent_whole_and_its_prompt_awaited(self):
        tmp, sent = self.serve(b'set_link', b' n0 off\r\n(qe', b'mu) ')
        hello_lab.monitor(tmp, 'set_link n0 off')
        self.served.join(10)
        self.assertEqual(sent, [b'set_link n0 off\n'])

    def test_a_monitor_that_closes_before_its_prompt_is_an_error(self):
        tmp, _ = self.serve(b'screendump /x')
        with self.assertRaisesRegex(RuntimeError, "QEMU's monitor, screendump: QEMU closed"):
            hello_lab.monitor(tmp, 'screendump /x')

    def test_no_monitor_is_an_error(self):
        with tempfile.TemporaryDirectory() as tmp, \
                self.assertRaisesRegex(RuntimeError, "QEMU's monitor, screendump"):
            hello_lab.monitor(tmp, 'screendump /x')


class NtpProbeTest(unittest.TestCase):
    def ask(self, answer):
        """serves() against a server that answers a request with ANSWER (None: never)."""
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as server:
            server.bind(('127.0.0.1', 0))
            server.settimeout(10)

            def run():
                request, peer = server.recvfrom(512)
                self.request = request
                if answer is not None:
                    server.sendto(answer, peer)

            thread = threading.Thread(target=run, daemon=True)
            thread.start()
            said = ntp_peer.serves('127.0.0.1', server.getsockname()[1])
            thread.join(10)
            return said

    def test_only_a_synchronized_servers_answer_counts(self):
        rest = bytes(47)
        self.assertTrue(self.ask(b'\x24' + rest))    # leap 0, version 4, mode 4 (server)
        self.assertEqual(self.request, b'\x23' + rest)
        self.assertFalse(self.ask(b'\xe4' + rest))   # leap 3: not synchronized
        self.assertFalse(self.ask(b'\x23' + rest))   # a client's request
        self.assertFalse(self.ask(b'\x24' + rest[1:]))
        self.assertFalse(self.ask(None))

    def test_nobody_there_is_no_server(self):
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
            s.bind(('127.0.0.1', 0))
            port = s.getsockname()[1]
        self.assertFalse(ntp_peer.serves('127.0.0.1', port))

    def test_a_server_that_never_synchronizes_is_stopped_at_the_bound(self):
        clock = Clock()
        proc = mock.Mock()
        proc.poll.return_value = None
        with mock.patch.object(ntp_peer.subprocess, 'Popen', return_value=proc), \
                mock.patch.object(ntp_peer, 'serves', return_value=False), \
                mock.patch.multiple(ntp_peer.time, monotonic=clock, sleep=clock.sleep), \
                self.assertRaisesRegex(RuntimeError, 'no synchronized time after 10 s'):
            ntp_peer.Chronyd('192.168.100.1', '192.168.100.0/24')
        self.assertLess(clock.now, 111.0)
        proc.terminate.assert_called_once_with()

    def test_a_server_that_ended_is_an_error_at_once(self):
        proc = mock.Mock(returncode=1)
        proc.poll.return_value = 1
        with mock.patch.object(ntp_peer.subprocess, 'Popen', return_value=proc), \
                mock.patch.object(ntp_peer, 'serves', side_effect=[False]), \
                self.assertRaisesRegex(RuntimeError, r'failed to start \(status 1\)'):
            ntp_peer.Chronyd('192.168.100.1', '192.168.100.0/24')


MAC = bytes.fromhex('027674720003')
OTHER_MAC = bytes.fromhex('02767472ffff')


def ipv4(proto, src, dst, payload):
    """An Ethernet frame holding an IPv4 packet (a 20-byte header) of PROTO."""
    header = bytes([0x45, 0]) + (20 + len(payload)).to_bytes(2, 'big') + \
        bytes([0, 0, 0, 0, 64, proto, 0, 0]) + socket.inet_aton(src) + socket.inet_aton(dst)
    return b'\xff' * 6 + MAC + b'\x08\x00' + header + payload


def dhcp(kind, src='0.0.0.0', ciaddr='0.0.0.0', xid=0x01020304, options=b'', ports=(68, 67),
         magic=dhcp_watch.MAGIC):
    """A DHCP message of message type KIND (option 53 after OPTIONS) in a UDP datagram."""
    bootp = bytearray(236)
    bootp[0] = 1
    bootp[4:8] = xid.to_bytes(4, 'big')
    bootp[12:16] = socket.inet_aton(ciaddr)
    body = bytes(bootp) + magic + options + bytes([53, 1, kind, 255])
    udp = ports[0].to_bytes(2, 'big') + ports[1].to_bytes(2, 'big') + \
        (8 + len(body)).to_bytes(2, 'big') + b'\0\0'
    return ipv4(17, src, '255.255.255.255', udp + body)


def arp(sender, target, mac=MAC):
    body = bytes([0, 1, 8, 0, 6, 4, 0, 1]) + mac + socket.inet_aton(sender) + b'\0' * 6 + \
        socket.inet_aton(target)
    return b'\xff' * 6 + mac + b'\x08\x06' + body


class DhcpWatchTest(unittest.TestCase):
    def test_each_dhcp_message_is_its_type_with_source_xid_and_ciaddr(self):
        for code, name in dhcp_watch.MESSAGE_TYPES.items():
            self.assertEqual(dhcp_watch.classify(dhcp(code, '169.254.9.8', '192.168.100.7'),
                                                 MAC),
                             (name, {'src': '169.254.9.8', 'xid': 0x01020304,
                                     'ciaddr': '192.168.100.7', 'yiaddr': '0.0.0.0'}))
        # A pad and another option before option 53; a server's message (from port 67).
        self.assertEqual(dhcp_watch.classify(dhcp(2, options=b'\0' + bytes([61, 2, 1, 2]),
                                                  ports=(67, 68)), MAC)[0], 'offer')

    def test_what_is_not_a_whole_dhcp_message_is_nothing(self):
        self.assertIsNone(dhcp_watch.classify(dhcp(1, magic=b'\0\0\0\0'), MAC))
        self.assertIsNone(dhcp_watch.classify(dhcp(1, ports=(5353, 5353)), MAC))
        self.assertIsNone(dhcp_watch.classify(dhcp(1)[:-30 - 240], MAC))
        self.assertIsNone(dhcp_watch.classify(dhcp(1)[:13], MAC))
        self.assertIsNone(dhcp_watch.classify(dhcp(99), MAC))  # no such message type

    def test_an_arp_is_the_guests_alone(self):
        self.assertEqual(dhcp_watch.classify(arp('169.254.1.2', '169.254.1.2'), MAC),
                         ('arp', {'sender': '169.254.1.2', 'target': '169.254.1.2'}))
        self.assertIsNone(dhcp_watch.classify(arp('192.168.100.1', '192.168.100.9', OTHER_MAC),
                                              MAC))
        self.assertIsNone(dhcp_watch.classify(arp('169.254.1.2', '169.254.1.2')[:41], MAC))
        echo = ipv4(1, '192.168.100.1', '192.168.100.79', bytes([8, 0, 0, 0]))
        self.assertIsNone(dhcp_watch.classify(echo, MAC))

    def test_the_next_discover_doubles_the_wait_up_to_64_s(self):
        self.assertIsNone(dhcp_watch.next_discover([]))
        self.assertEqual(dhcp_watch.next_discover([10.0]), (13.0, 15.5, 2))
        self.assertEqual(dhcp_watch.next_discover([10.0, 14.9, 22.1]), (37.1, 39.6, 4))
        # The edges of each interval, 1 s and the slack either side: taken.
        self.assertEqual(dhcp_watch.next_discover([0.0, 2.5, 2.5 + 6.5])[2], 4)
        self.assertEqual(dhcp_watch.next_discover([0.0, 5.5, 5.5 + 9.5])[2], 4)
        times = [0.0]
        for wait in (4, 8, 16, 32, 64, 64):
            times.append(times[-1] + wait)
        self.assertEqual(dhcp_watch.next_discover(times)[:2], (times[-1] + 63, times[-1] + 65.5))

    def test_a_discover_off_its_interval_is_named(self):
        for times in ([0.0, 2.4], [0.0, 5.6], [0.0, 4.0, 10.4], [0.0, 4.0, 13.6]):
            self.assertIsInstance(dhcp_watch.next_discover(times), str, times)

    def test_race_names_the_link_local_announcement_against_the_offer(self):
        watch = dhcp_watch.Watch.__new__(dhcp_watch.Watch)
        watch.seen = [(1.0, 'discover', {'src': '0.0.0.0'}),
                      (2.0, 'arp', {'sender': '0.0.0.0', 'target': '169.254.3.4'}),
                      (2.5, 'arp', {'sender': '169.254.3.4', 'target': '169.254.0.1'}),
                      (3.0, 'arp', {'sender': '169.254.3.4', 'target': '169.254.3.4'}),
                      (4.0, 'discover', {'src': '0.0.0.0'}),
                      (4.5, 'arp', {'sender': '169.254.3.4', 'target': '169.254.3.4'}),
                      (7.0, 'offer', {'src': '192.168.100.1'}),
                      (7.1, 'request', {'src': '0.0.0.0'}),
                      (9.0, 'discover', {'src': '0.0.0.0'})]
        self.assertIsNone(dhcp_watch.Watch.race(
            type('W', (), {'seen': watch.seen[:6]})()))
        # The OFFER answers the last DISCOVER before it; the first announcement (an ARP
        # whose sender is its target) counts.
        self.assertEqual(watch.race(), 'the OFFER 3.0 s after its DISCOVER; its 169.254/16 '
                         'address announced 4.0 s before the OFFER; 4 ARP(s) of the guest; '
                         'REQUEST from 0.0.0.0')
        watch.seen.append((8.0, 'request', {'src': '169.254.3.4'}))
        self.assertEqual(watch.requests_from(), {'0.0.0.0', '169.254.3.4'})
        watch.seen = [(1.0, 'offer', {}), (2.0, 'arp', {'sender': '169.254.3.4',
                                                        'target': '169.254.3.4'})]
        self.assertTrue(watch.race().startswith('its 169.254/16 address announced 1.0 s after'))
        watch.seen = [(1.0, 'offer', {})]
        self.assertTrue(watch.race().startswith('no 169.254/16 address announced'))


class FakeWatch:
    """DISCOVERs at the CLOCK's times DISCOVERS, seen once it passes each."""

    def __init__(self, clock, discovers):
        self.clock, self.discovers = clock, discovers

    def times(self, kind):
        assert kind == 'discover'
        return [at for at in self.discovers if at <= self.clock.now]

    def wait_count(self, kind, count, within):
        if count > len(self.discovers) or self.discovers[count - 1] > self.clock.now + within:
            self.clock.now += within
            return False
        self.clock.now = max(self.clock.now, self.discovers[count - 1])
        return True


class StartBeforeDiscoverTest(unittest.TestCase):
    def started(self, discovers):
        """Where dnsmasq's start falls (clock time) when the checks end at 100, and what
        start_before_discover returned."""
        clock, at = Clock(), []
        with mock.patch.multiple(hello.time, monotonic=clock, sleep=clock.sleep), \
                contextlib.redirect_stdout(io.StringIO()):
            got = hello.start_before_discover(FakeWatch(clock, discovers),
                                              lambda: at.append(clock.now))
        return got, at

    def test_dnsmasq_starts_its_lead_before_the_next_discovers_earliest_moment(self):
        # The fourth DISCOVER may leave from 92 + 16 - 1: dnsmasq at 2 s before.
        self.assertEqual(self.started([80.0, 84.0, 92.0]), (4, [105.0]))

    def test_a_moment_already_past_waits_for_that_discover_and_aims_at_the_next(self):
        # The third may leave from 94 + 7 = 101, under the lead's 2 s from now: it comes at
        # 102, and the fourth from 102 + 15.
        self.assertEqual(self.started([90.0, 94.0, 102.0]), (4, [115.0]))

    def test_no_discover_or_one_off_its_interval_starts_nothing(self):
        got, at = self.started([])
        self.assertEqual((got, at), ('no DISCOVER on tap0 by now', []))
        got, at = self.started([80.0, 90.0])
        self.assertIsInstance(got, str)
        self.assertEqual(at, [])
        got, at = self.started([90.0, 94.0])  # the third never comes
        self.assertTrue(got.startswith('no DISCOVER 3'), got)
        self.assertEqual(at, [])

    def test_nothing_starts_before_the_link_local_address_is_bound(self):
        clock, at = Clock(), []
        with mock.patch.multiple(hello.time, monotonic=clock, sleep=clock.sleep):
            got = hello.start_before_discover(FakeWatch(clock, [80.0, 84.0, 92.0]),
                                              lambda: at.append(clock.now), lambda: False)
        self.assertEqual((got, at), ('no 169.254/16 address before the DHCP server\'s start',
                                     []))


if __name__ == '__main__':
    unittest.main()
