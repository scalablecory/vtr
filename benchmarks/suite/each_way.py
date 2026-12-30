#!/usr/bin/env python3
"""Carries what servers/beside/Joiner.cs says to memcached, for a machine on Hyper-V.

  each_way.py PORT TO                 # from PORT of 127.0.0.1 to the port TO, both in WSL

What a program on Windows says to 127.0.0.1 of WSL goes through a relay of WSL's own. That one
stands still for good when much goes both ways on one connection (servers/beside/relay_try.py shows
it). So the joiner has two connections here for each one to memcached: the questions come on one,
and the answers go on the other. The first byte of each says which it is, `Q` or `A`, and the next
eight say which two belong together. When both are there, and memcached, `K` comes before the first
answer, and then the first question may come.

Each way takes nothing more while what it has does not get away. The end of the questions is passed
on; any other end is the end of all three. It runs on the databases' processors and counts as one of
them: what it computes, memcached would not without the machine.
"""
import contextlib
import selectors
import socket
import sys

READ, WRITE = selectors.EVENT_READ, selectors.EVENT_WRITE
ROOM = memoryview(bytearray(1 << 18))  # for all: a new one each time took half as long again
WORD = 9


class Way:
    """What goes from one socket to another."""

    def __init__(self, source, to):
        self.source, self.to, self.waits, self.ended = source, to, b'', False

    def goes(self):
        """As far as it gets without waiting."""
        has = self.waits
        try:
            if not has:
                has = ROOM[:self.source.recv_into(ROOM)]
                if not has:
                    self.ended = True
                    self.to.shutdown(socket.SHUT_WR)
            while has:
                has = has[self.to.send(has):]
        except BlockingIOError:
            pass
        if has or self.waits:
            self.waits = memoryview(bytes(has))


class Pair:
    """A connection to memcached, and the two that belong to it."""

    def __init__(self, loop, asks, hears, port):
        self.loop, self.there = loop, socket.create_connection(('127.0.0.1', port))
        self.asks, self.hears = asks, hears
        self.lines = asks, hears, self.there
        for each in self.lines:
            each.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
            each.setblocking(False)
        self.down, self.up = Way(asks, self.there), Way(self.there, hears)
        self.waits_for, self.looked = dict.fromkeys(self.lines, 0), None
        self.look()

    def called(self, line, events):
        try:
            # Nothing is ever said on it, so it ends there when anything can be read.
            if line is self.hears and events & READ:
                raise OSError
            for way in (self.down, self.up):
                if events & (READ if line is way.source else WRITE if line is way.to else 0):
                    way.goes()
        except OSError:
            return self.close()
        if self.up.ended:
            return self.close()
        return self.look()

    def look(self):
        """Each way waits for its source, or for its other end while it holds something."""
        now = len(self.down.waits) > 0, self.down.ended, len(self.up.waits) > 0
        if now == self.looked:  # nearly always: it is asked after each question
            return
        self.looked = now
        wanted = {self.asks: 0, self.hears: READ, self.there: 0}
        for way in (self.down, self.up):
            if way.waits:
                wanted[way.to] |= WRITE
            elif not way.ended:
                wanted[way.source] |= READ
        for line, events in wanted.items():
            if events == self.waits_for[line]:
                continue
            if not self.waits_for[line]:
                self.loop.register(line, events, lambda now, line=line: self.called(line, now))
            elif events:
                self.loop.modify(line, events, lambda now, line=line: self.called(line, now))
            else:
                self.loop.unregister(line)
            self.waits_for[line] = events

    def close(self):
        for line, events in self.waits_for.items():
            if events:
                self.loop.unregister(line)
            line.close()
        self.waits_for = {}


class Door:
    """Takes the connections, and finds the two that belong together."""

    def __init__(self, loop, port, to):
        self.loop, self.to = loop, to
        self.listener = socket.create_server(('127.0.0.1', port), backlog=128)
        self.listener.setblocking(False)
        self.halves = {}  # by their word: those whose other one has not come yet
        loop.register(self.listener, READ, self.take)

    def take(self, _):
        try:
            line, _ = self.listener.accept()
        except OSError:  # it has gone already
            return
        line.setblocking(False)
        said = bytearray()
        self.loop.register(line, READ, lambda _: self.word(line, said))

    def word(self, line, said):
        """Its first bytes, or its end while it waits for the other one. It says no more before it
        was told that both are there."""
        try:
            piece = line.recv(WORD + 1 - len(said))
        except BlockingIOError:
            return
        except OSError:
            piece = b''
        waited = self.halves.get(bytes(said)) is line
        said += piece
        if not piece or len(said) > WORD or said[:1] not in (b'Q', b'A'):
            self.loop.unregister(line)
            if waited:
                del self.halves[bytes(said[:WORD])]
            line.close()
            return
        if len(said) < WORD:
            return
        mine, theirs = bytes(said), (b'A' if said[:1] == b'Q' else b'Q') + said[1:]
        if theirs not in self.halves:
            self.halves[mine] = line
            return
        both = {mine[:1]: line, theirs[:1]: self.halves.pop(theirs)}
        for each in both.values():
            self.loop.unregister(each)
        try:
            pair = Pair(self.loop, both[b'Q'], both[b'A'], self.to)
        except OSError:  # memcached is not there
            for each in both.values():
                each.close()
            return
        with contextlib.suppress(OSError):  # the pair sees its end
            pair.hears.send(b'K')


def main():
    port, to = map(int, sys.argv[1:])
    loop = selectors.DefaultSelector()
    Door(loop, port, to)
    while True:
        for key, events in loop.select():
            # One that was closed by another's turn has no place in the map any more.
            if loop.get_map().get(key.fd) is key:
                key.data(events)


if __name__ == '__main__':
    main()
