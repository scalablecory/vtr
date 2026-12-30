"""How often a server waited for PostgreSQL: by the order of what went to and fro, never by time.

A round trip more is something that the server asked after it had an answer. What it asked first is
trip 1, what it asked with an answer to that in its hands is trip 2. So a pause of the server, of
PostgreSQL or of the whole computer is none.

What passes the messages (asking.Relay), or takes them down (machine/wire.py), tells them here in
their order. It holds the answers back for a while: what a server asks without waiting for them has
then been sent before the first of them arrives. A server that stops for longer than that in the
middle of what it sends in one go is the one pause that would still count: the relay waits for a
server on this Linux to go on, and where that cannot be seen the case says so (UNSEEN).
"""
import struct

ALONE = 80877103, 80877104  # asks for TLS or GSSAPI, which PostgreSQL answers with one byte
# Where nobody sees the server's threads: in the databases' machine, and from here on Windows.
UNSEEN = ('or the server stood still for longer than the answers are held (0.4 s) between two '
          'statements of a batch, which cannot be seen here')


class Line:
    """One connection of the server, by PostgreSQL's protocol. A unit is what PostgreSQL answers
    with one ReadyForQuery."""

    def __init__(self, new):
        self.starting = new  # its first message has no type
        self.new, self.used = new, not new  # used: for a statement, not only opened or prepared
        self.to_come, self.part = 0, 0  # answers of one byte; the trip of a message begun
        self.asked_bytes, self.gone_bytes = bytearray(), bytearray()
        self.units, self.next_unit = [0], False
        self.answering, self.gone = 0, 0
        self.answers = []  # (first byte, trip) of what went to the server, by its place in all that
        self.heard = 0  # the last trip of which the server has something of the answer

    def asked(self, data, trip):
        if not self.asked_bytes:
            self.part = trip  # nobody waits in the middle of a message, so its first byte counts
        self.asked_bytes += data
        while (size := self.size_of_first()) is not None:
            kind = b'' if self.starting else bytes(self.asked_bytes[:1])
            code = struct.unpack_from('>I', self.asked_bytes, 4)[0] if self.starting else 0
            del self.asked_bytes[:size]
            self.message(kind, code)
            self.part = trip

    def size_of_first(self):
        begin = 0 if self.starting else 1
        if len(self.asked_bytes) < begin + (8 if self.starting else 4):
            return None
        size = begin + struct.unpack_from('>I', self.asked_bytes, begin)[0]
        return size if size <= len(self.asked_bytes) else None

    def message(self, kind, code):
        if kind == b'X':  # it ends the connection, and has no answer
            return
        if kind and kind != b'p' and self.next_unit:
            self.units.append(0)
            self.next_unit = False
        self.units[-1] = max(self.units[-1], self.part)
        if self.starting:
            if code in ALONE:
                self.to_come += 1
            else:
                self.starting, self.next_unit = False, True
        elif kind in b'SQ':  # Sync and Query, each answered by a ReadyForQuery
            self.next_unit = True
        self.used = self.used or kind in (b'B', b'Q')

    def went(self, data):
        """PostgreSQL's answer is on its way to the server."""
        begin = self.gone
        self.gone += len(data)
        alone = min(self.to_come, len(data))
        self.to_come -= alone
        self.note(begin)
        self.gone_bytes += data[alone:]
        while len(self.gone_bytes) >= 5:
            size = 1 + struct.unpack_from('>I', self.gone_bytes, 1)[0]
            if size > len(self.gone_bytes):
                break
            if self.note(begin) and self.gone_bytes[0] == ord('Z'):
                self.answering += 1
            del self.gone_bytes[:size]
        if self.gone_bytes:
            self.note(begin)

    def note(self, begin):
        """Gives whether it answers something: what was asked before the count is not known."""
        if self.answering == len(self.units) or not self.units[self.answering]:
            return False
        self.answers.append((begin, self.units[self.answering]))
        return True

    def arrived(self, upto=None):
        """The server has the answers up to that byte."""
        while self.answers and (upto is None or self.answers[0][0] < upto):
            self.heard = max(self.heard, self.answers.pop(0)[1])

    def last_gone(self):
        return max([self.heard, *(trip for _, trip in self.answers)])


class Trips:
    """Those of one call, or of several at once when `across` is not set: an answer on one
    connection then says nothing of what is asked on another."""

    def __init__(self, across=True):
        self.across, self.lines = across, {}

    def opened(self, line):
        self.lines[line] = Line(True)

    def line(self, line):
        return self.lines.setdefault(line, Line(False))

    def asked(self, line, data):
        its = self.line(line)
        before = [its.heard]
        if self.across:  # where an answer is that the server used for something elsewhere, unseen
            before += [other.last_gone() for other in self.lines.values()
                       if other is not its and other.used]
        its.asked(data, 1 + max(before))

    def went(self, line, data):
        self.line(line).went(data)

    def arrived(self, line, upto=None):
        self.line(line).arrived(upto)

    def most(self):
        """The trips. A connection that was only opened or made ready meanwhile was not waited for:
        whoever waits for one then sends a statement on it."""
        return max((max(its.units) for its in self.lines.values() if its.used), default=0)
