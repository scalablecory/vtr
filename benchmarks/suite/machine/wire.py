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
import trips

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
# go at once by the two other filters: TCP waits for these itself, in the middle of a request too.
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
# Each packet takes the room of the longest until tcpdump has written it: with its own settings
# that is room for 8, and it missed most of the 500 answers that come at once. This is for 1,000.
ROOM = '-s', '66000', '-B', '65536'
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


def packets(capture):
    """The IP packet, its TCP segment and what that carries, of each frame in such a file."""
    magic, _, _, _, _, _, link = struct.unpack_from('<IHHiIII', capture)
    if (magic, link) != (PCAP, 1):
        raise control.Lost('tcpdump wrote a file that is not known here')
    at = 24
    while at < len(capture):
        size, = struct.unpack_from('<I', capture, at + 8)
        ip, at = capture[at + 30:at + 16 + size], at + 16 + size
        tcp = ip[(ip[0] & 15) * 4:int.from_bytes(ip[2:4], 'big') or len(ip)]
        yield ip, tcp, tcp[(tcp[12] >> 4) * 4:]


class Stream:
    """One direction of a connection: its bytes in their order, each once."""

    def __init__(self, first):
        self.first, self.end, self.early = first, 0, {}
        self.there = 0  # so many bytes the other side says it has

    def place(self, number):
        """How many bytes went before the one of this number."""
        return self.end + (number - self.first - self.end + 2**31) % 2**32 - 2**31

    def take(self, number, data):
        """What of it, and of what came too early, is new and next."""
        self.early[self.place(number)] = data
        new = bytearray()
        for begin, some in sorted(self.early.items()):
            if begin > self.end:
                break
            new += some[self.end - begin:]
            self.end = max(self.end, begin + len(some))
            del self.early[begin]
        return bytes(new)


def order_of(capture, at, trips):
    """Tells `trips` what went to and from the database at that port. The machine sees an answer
    when it leaves; the server has it when a segment of its own says so. So what crossed the answer
    on its way was not asked after it."""
    lines, count = {}, 0
    for ip, tcp, data in packets(capture):
        source, target, number, said = struct.unpack_from('>HHII', tcp)
        from_server, starts = target == at, bool(tcp[13] & 2)
        client = (ip[12:16], source) if from_server else (ip[16:20], target)
        if client not in lines or (starts and from_server):
            count += 1
            line = lines[client] = count, *(
                [Stream(number + starts), Stream(said)] if from_server else
                [Stream(said), Stream(number + starts)])
            if starts:
                trips.opened(count)
        line, asked, gone = lines[client]
        if starts:
            if not from_server:
                gone.first = number + 1
            continue
        other, its = (gone, asked) if from_server else (asked, gone)
        if tcp[13] & 16:
            other.there = max(other.there, other.place(said))
        if from_server:
            trips.arrived(line, gone.there)
        if data and (new := its.take(number, data)):
            (trips.asked if from_server else trips.went)(line, new)
    # The end of a connection has a number too, and no byte.
    if any(stream.early or stream.there > stream.end + 1
           for _, *both in lines.values() for stream in both):
        raise control.Lost('tcpdump has missed something')


def taken_down(capture):
    """What the clients sent, by a file of tcpdump's from an Ethernet card: the bytes of each
    connection in their order, one connection after the other, each once however often it was
    sent."""
    streams = {}
    for ip, tcp, data in packets(capture):
        port, _, number = struct.unpack_from('>HHI', tcp)
        starts = bool(tcp[13] & 2)  # its first byte has the next number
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
    unseen = trips.UNSEEN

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
        sent = bytearray()
        with self.capturing('tcp dst port %d') as file:
            yield sent
        sent += taken_down(bytes(file))

    @contextlib.contextmanager
    def counting(self, across=True):
        """Gives the Trips of what is asked meanwhile, whole once this has ended."""
        its = trips.Trips(across)
        with self.capturing('tcp port %d') as file:
            yield its
        order_of(bytes(file), self.at, its)

    @contextlib.contextmanager
    def capturing(self, what):
        """Gives a bytearray, which has tcpdump's file once this has ended."""
        unit, file, its = UNIT % self.at, FILE % self.at, bytearray()
        self.way.run('sh', '-c', 'rm -f "$0"; systemctl reset-failed "$1" 2>/dev/null; true', file,
                     unit)
        self.way.run('systemd-run', '--quiet', '--collect', '--unit', unit, 'tcpdump', '-i',
                     card_of(self.way), '-n', '--immediate-mode', '-U', '-Z', 'root', *ROOM, '-w',
                     file,
                     what % self.at)
        try:
            # Its file begins once it listens.
            self.way.run('sh', '-c', 'for i in $(seq 100); do [ -s "$0" ] && exit; sleep 0.1; done;'
                         ' echo tcpdump did not start >&2; exit 1', file)
            yield its
            time.sleep(SETTLES)
        finally:
            self.way.run('systemctl', 'stop', unit, check=False)
        its += base64.b64decode(self.way.run('base64', file))
        self.way.run('rm', '-f', file)

    def close(self):
        """Nothing else stays there between the calls."""
        self.way.run('sh', '-c', NO_QUEUE % {'card': card_of(self.way)})
        self.begin_with('')
