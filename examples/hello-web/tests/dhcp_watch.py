"""What crosses a lab's tap0 for DHCPv4 (hello_qemu_test.py --rtc DATE): every DHCP message
and each ARP of the guest's MAC, from a packet socket on the interface, with the time it was
seen. The test reads the client's DISCOVERs from it to start
dnsmasq at a fixed point before the next one (next_discover), and afterwards what the lease
went through: when the guest bound its 169.254/16 address against the OFFER, and the
REQUEST's source (race()).

    watch = dhcp_watch.Watch('tap0', hello_lab.MAC)    # before the guest powers on
    ...
    watch.stop()

Tests: tools/tests/test_hello_lab.py (frames built by hand through classify).
"""
import socket
import struct
import threading
import time

ETH_P_ALL = 0x0003
# RFC 2131 4.1, and dhcp::config's initial_retransmit and max_retransmit: the client's n-th
# retransmission waits 4 s doubled n times, at most 64 s, each randomized by up to 1 s.
FIRST_WAIT_S, MAX_WAIT_S, JITTER_S = 4.0, 64.0, 1.0
# What the host adds to an interval it sees: QEMU's and the guest's scheduling.
SLACK_S = 0.5
MESSAGE_TYPES = {1: 'discover', 2: 'offer', 3: 'request', 4: 'decline', 5: 'ack', 6: 'nak',
                 7: 'release', 8: 'inform'}
MAGIC = b'\x63\x82\x53\x63'


def _ip(raw):
    return socket.inet_ntoa(raw)


def classify(frame, mac):
    """What an Ethernet FRAME is to the watch: (kind, fields) for a DHCP message (kind its
    message type's name; fields src, xid, ciaddr, yiaddr) or an ARP whose sender is MAC
    (bytes; kind 'arp', fields sender and target); None for anything else, a truncated frame
    included."""
    if len(frame) < 14:
        return None
    kind = struct.unpack('!H', frame[12:14])[0]
    if kind == 0x0806:
        if len(frame) < 42 or frame[22:28] != mac:
            return None
        return 'arp', {'sender': _ip(frame[28:32]), 'target': _ip(frame[38:42])}
    if kind != 0x0800 or len(frame) < 34:
        return None
    ihl = (frame[14] & 0x0f) * 4
    proto, src = frame[23], _ip(frame[26:30])
    at = 14 + ihl
    if proto != 17 or len(frame) < at + 8:
        return None
    sport, dport = struct.unpack('!HH', frame[at:at + 4])
    if 67 not in (sport, dport):
        return None
    bootp = frame[at + 8:]
    if len(bootp) < 240 or bootp[236:240] != MAGIC:
        return None
    options, i, message = bootp[240:], 0, None
    while i < len(options) and options[i] != 255:
        if options[i] == 0:
            i += 1
            continue
        if i + 1 >= len(options):
            break
        code, size = options[i], options[i + 1]
        if code == 53 and size == 1 and i + 2 < len(options):
            message = MESSAGE_TYPES.get(options[i + 2])
        i += 2 + size
    if message is None:
        return None
    return message, {'src': src, 'xid': struct.unpack('!I', bootp[4:8])[0],
                     'ciaddr': _ip(bootp[12:16]), 'yiaddr': _ip(bootp[16:20])}


def next_discover(times):
    """When the client's next DISCOVER may leave, from those seen (TIMES, ascending, the
    first the exchange's first): (earliest, latest, its 1-based index), or a problem string
    when an interval seen is not the one RFC 2131 4.1's backoff gives (the client began
    again, or a DISCOVER was not seen); None before the first."""
    if not times:
        return None
    wait = FIRST_WAIT_S
    for n in range(1, len(times)):
        gap = times[n] - times[n - 1]
        if not wait - JITTER_S - SLACK_S <= gap <= wait + JITTER_S + SLACK_S:
            return 'DISCOVER %d came %.1f s after the one before, not %.0f +/- %.0f s' % (
                n + 1, gap, wait, JITTER_S)
        wait = min(wait * 2, MAX_WAIT_S)
    return times[-1] + wait - JITTER_S, times[-1] + wait + JITTER_S + SLACK_S, len(times) + 1


class Watch:
    """A packet socket on IFACE, noting what classify() makes of each frame, as (time.monotonic(),
    kind, fields) in `seen`, until stop(). MAC: the guest's, as 'xx:xx:...'."""

    def __init__(self, iface, mac):
        self.mac = bytes.fromhex(mac.replace(':', ''))
        self.sock = socket.socket(socket.AF_PACKET, socket.SOCK_RAW, socket.htons(ETH_P_ALL))
        self.sock.bind((iface, ETH_P_ALL))
        self.sock.settimeout(0.2)
        self.seen = []
        self.done = False
        self.thread = threading.Thread(target=self._run, daemon=True)
        self.thread.start()

    def _run(self):
        while not self.done:
            try:
                frame = self.sock.recv(65536)
            except socket.timeout:
                continue
            except OSError:
                return
            got = classify(frame, self.mac)
            if got:
                self.seen.append((time.monotonic(), got[0], got[1]))

    def times(self, kind):
        return [at for at, k, _ in list(self.seen) if k == kind]

    def wait_count(self, kind, count, within):
        """Whether COUNT messages of KIND have been seen, waiting up to WITHIN seconds."""
        deadline = time.monotonic() + within
        while len(self.times(kind)) < count:
            if time.monotonic() > deadline:
                return False
            time.sleep(0.05)
        return True

    def race(self):
        """What the lease went through, as a line: the OFFER's time against the guest's first
        announcement of a 169.254/16 address (an ARP whose sender and target are that
        address), and each REQUEST's source; or None before an OFFER."""
        seen = list(self.seen)
        offers = [at for at, kind, _ in seen if kind == 'offer']
        if not offers:
            return None
        bound = [at for at, kind, f in seen if kind == 'arp' and
                 f['sender'] == f['target'] and f['sender'].startswith('169.254.')]
        arps = sum(1 for _, kind, _ in seen if kind == 'arp')
        sources = sorted({f['src'] for _, kind, f in seen if kind == 'request'})
        asked = [at for at, kind, _ in seen if kind == 'discover' and at <= offers[0]]
        if bound:
            when = 'its 169.254/16 address announced %.1f s %s the OFFER' % (
                abs(offers[0] - bound[0]), 'before' if bound[0] < offers[0] else 'after')
        else:
            when = 'no 169.254/16 address announced'
        # dnsmasq's ping of the offered address never crosses tap0 (no host answers its ARP):
        # the OFFER's delay after the DISCOVER is what shows it.
        late = 'the OFFER %.1f s after its DISCOVER; ' % (offers[0] - asked[-1]) if asked else ''
        return '%s%s; %d ARP(s) of the guest; REQUEST from %s' % (
            late, when, arps, ', '.join(sources) or 'nowhere')

    def requests_from(self):
        """The sources of the REQUESTs seen."""
        return {f['src'] for _, kind, f in list(self.seen) if kind == 'request'}

    def stop(self):
        self.done = True
        self.thread.join()
        self.sock.close()
