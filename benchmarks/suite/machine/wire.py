"""What conformance.py does to the network of the databases' machine: it holds back what a database
sends, and takes down what a server sent it. The machine's own kernel does both, so a server calls
PostgreSQL and memcached themselves all the time.

No measured run has either: suite.py asks what_is_set() before each start.
"""
import base64
import contextlib
import functools
import re
import struct
import time

import control

# Our queue, by a handle that no system gives by itself. It is there from before the first
# connection until after the last: a card that gets another queue loses what it is sending just
# then, and a connection that lost something sends less at once from then on: more round trips.
QUEUE = """set -e
tc qdisc show dev %(card)s | grep -q '^qdisc prio 5e:' && exit 0
tc qdisc add dev %(card)s root handle 5e: prio bands 4 priomap 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0
tc qdisc add dev %(card)s parent 5e:4 handle 5f: netem delay 0ms limit 100000"""
NO_QUEUE = "tc qdisc show dev %(card)s | grep -q '^qdisc prio 5e:' || exit 0; " \
           'tc qdisc del dev %(card)s root'
# The delay is of what a database says: its bare acknowledgements, and its yes to a new connection,
# go at once by the two other filters, or the time of a call would count TCP's own round trips too.
HOLD = """set -e
trap 'tc filter del dev %(card)s parent 5e:' EXIT
tc qdisc change dev %(card)s parent 5e:4 handle 5f: netem delay %(delay)dms limit 100000
at_once='flowid 5e:1'
of="tc filter add dev %(card)s parent 5e: protocol ip"
port='match ip sport %(port)d 0xffff'
$of prio 1 u32 $port match u16 0 0xff80 at 2 match u8 0x10 0x3f at 33 $at_once
$of prio 1 u32 $port match u8 0x02 0x02 at 33 $at_once
$of prio 2 u32 $port flowid 5e:4
trap - EXIT
"""
# TCP sends ten packets and waits for word of them, and PostgreSQL's answers to 20 queries in a row
# are 20 packets: with a delay that is a round trip too many. So a connection may begin with more. A
# server's TCP waits so too, in the middle of a long request: 500 queries are 23 KB. The word that
# it waits for would come with the first answer, which is held back, so the machine gives it at
# once.
WIDE = 'initcwnd 1000 quickack 1'
ROUTES = """ip -4 route show dev %(card)s | sed -E 's/ *(initcwnd|quickack) [0-9]+//g' |
while read -r route; do
    ip -4 route change $route dev %(card)s %(wide)s || exit 1
done"""
OWN = 'noqueue', 'mq', 'fq_codel', 'pfifo_fast', 'fq'  # queues that a system has by itself
UNIT = 'capture-%d'
FILE = '/run/capture-%d.pcap'
PCAP = 0xa1b2c3d4
SETTLES = 0.3  # seconds until tcpdump has written what has arrived


@functools.lru_cache
def card_of(way):
    """The name of the machine's network card, which is another one in QEMU than on Hyper-V."""
    found = re.search(r' dev (\S+)', way.run('ip', '-4', '-o', 'route', 'show', 'default'))
    if not found:
        raise control.Lost('the databases\' machine has no way out of its network')
    return found[1]


def what_is_set(way):
    """Whether something here acts on the machine's network, by a sentence; empty: nothing does."""
    queues, routes, captures = way.run(
        'sh', '-c', "tc qdisc show; echo; ip -4 route show; echo; pgrep -x tcpdump | wc -l"
    ).rsplit('\n\n', 2)
    strange = sorted({kind for kind in re.findall(r'^qdisc (\S+)', queues, re.M)
                      if kind not in OWN})
    return ' and '.join([*(['its network has a queue that is not its own (%s)' %
                            ', '.join(strange)] if strange else []),
                         *(['its connections begin with more than others do']
                           if 'initcwnd' in routes else []),
                         *(['tcpdump runs there'] if int(captures) else [])])


def taken_down(capture):
    """What the clients sent, by a file of tcpdump's from an Ethernet card: the bytes of each
    connection in their order, one connection after the other, each once however often it was
    sent."""
    magic, _, _, _, _, _, link = struct.unpack_from('<IHHiIII', capture)
    if (magic, link) != (PCAP, 1):
        raise control.Lost('tcpdump wrote a file that is not known here')
    streams, at = {}, 24
    while at < len(capture):
        size, = struct.unpack_from('<I', capture, at + 8)
        packet, at = capture[at + 16:at + 16 + size], at + 16 + size
        ip = packet[14:]
        tcp = ip[(ip[0] & 15) * 4:int.from_bytes(ip[2:4], 'big') or len(ip)]
        port, _, number = struct.unpack_from('>HHI', tcp)
        starts = bool(tcp[13] & 2)  # its first byte has the next number
        data = tcp[(tcp[12] >> 4) * 4:]
        # The same port again after a start is another connection.
        if starts or (ip[12:16], port) not in streams:
            streams.setdefault((ip[12:16], port), []).append((number + starts, {}))
        begin, pieces = streams[ip[12:16], port][-1]
        if data:
            pieces.setdefault((number - begin + 2**31) % 2**32 - 2**31, data)
    out = bytearray()
    for connection in (one for some in streams.values() for one in some):
        end = min(connection[1], default=0)
        for begin, data in sorted(connection[1].items()):
            if begin > end:
                raise control.Lost('tcpdump has missed %d bytes' % (begin - end))
            out += data[end - begin:]
            end = max(end, begin + len(data))
    return bytes(out)


class Wire:
    """Between a server and the database at this port. asking.Relay has the same calls. Made before
    the server connects."""
    port = None  # none of its own: the server is told the database's

    def __init__(self, way, port):
        self.way, self.at = way, port
        self.begin_with(WIDE)
        self.way.run('sh', '-c', QUEUE % {'card': card_of(way)})

    def begin_with(self, wide):
        self.way.run('sh', '-c', ROUTES % {'card': card_of(self.way), 'wide': wide})

    @contextlib.contextmanager
    def holding(self, seconds):
        """Meanwhile what the database sends arrives that many seconds later."""
        card = card_of(self.way)
        self.way.run('sh', '-c', HOLD % {'card': card, 'delay': round(seconds * 1000),
                                         'port': self.at})
        try:
            yield
        finally:
            time.sleep(seconds)  # or what comes next would overtake what it still holds
            self.way.run('tc', 'filter', 'del', 'dev', card, 'parent', '5e:')

    @contextlib.contextmanager
    def noting(self):
        """Gives a bytearray, which has all that was sent to the database once this has ended."""
        unit, file, sent = UNIT % self.at, FILE % self.at, bytearray()
        self.way.run('sh', '-c', 'rm -f "$0"; systemctl reset-failed "$1" 2>/dev/null; true', file,
                     unit)
        self.way.run('systemd-run', '--quiet', '--collect', '--unit', unit, 'tcpdump', '-i',
                     card_of(self.way), '-n', '--immediate-mode', '-U', '-Z', 'root', '-w', file,
                     'tcp dst port %d' % self.at)
        try:
            # Its file begins once it listens.
            self.way.run('sh', '-c', 'for i in $(seq 100); do [ -s "$0" ] && exit; sleep 0.1; done;'
                         ' echo tcpdump did not start >&2; exit 1', file)
            yield sent
            time.sleep(SETTLES)
        finally:
            self.way.run('systemctl', 'stop', unit, check=False)
        sent += taken_down(base64.b64decode(self.way.run('base64', file)))
        self.way.run('rm', '-f', file)

    def close(self):
        """Nothing else stays there between the calls."""
        self.way.run('sh', '-c', NO_QUEUE % {'card': card_of(self.way)})
        self.begin_with('')
