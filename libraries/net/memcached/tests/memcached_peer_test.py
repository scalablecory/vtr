#!/usr/bin/env python3
"""The library against a real memcached: memcached_peer_test.py PROGRAM

PROGRAM is memcached_peer (memcached_peer.cpp), which does what the lines on its standard input
say and answers each with one line. This script stops the server, lets it go on, kills it and
starts it again, and asks what the program makes of that. No time of this script is compared with
one of the program, but that a call ends: a busy machine makes the test slower, not wrong.

Where memcached is not there, this is skipped (77).
"""
import subprocess
import sys

from own_server import own_server


class Program:
    def __init__(self, *words):
        self.child = subprocess.Popen(words, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                      text=True)
        self.console = []

    def ask(self, line):
        self.child.stdin.write(line + '\n')
        self.child.stdin.flush()
        while True:
            told = self.child.stdout.readline().strip()
            print('%s: %s' % (line, told or '(the program ended)'), flush=True)
            if not told.startswith('memcached: '):
                return told
            self.console.append(told)  # for the person who runs the program

    def end(self):
        self.child.stdin.close()
        self.child.wait(30)
        return self.child.returncode


def expect(told, *good):
    assert told in good, 'it said %r, and not %s' % (told, ' or '.join(map(repr, good)))


def talk(server, program):
    expect(program.ask('values'), 'good')
    expect(program.ask('crowd'), 'good')
    expect(program.ask('places'), 'good')
    expect(program.ask('late %d 200' % server.process.pid), 'good')
    expect(program.ask('put lamp blue'), 'yes')
    expect(program.ask('get lamp'), 'blue')

    server.pause()
    expect(program.ask('get lamp'), 'none')
    expect(program.ask('hurry'), 'good')  # a hundred calls that take less than one wait
    expect(program.ask('trouble'), 'the server says nothing')
    expect(program.ask('hurry'), 'good')
    server.go_on()
    expect(program.ask('until lamp'), 'blue')
    assert program.console == [
        'memcached: 127.0.0.1, port %d: the server says nothing. While that is so, nothing is '
        'found there and nothing is kept.' % server.port,
        'memcached: the server answers again'], program.console

    server.stop()
    expect(program.ask('get lamp'), 'none')
    expect(program.ask('hurry'), 'good')
    # Small enough for a value to be too large, and for the memory to be full, which it says.
    server.start('-I', '32k', '-o', 'slab_chunk_max=16', '-m', '2', '-M')
    expect(program.ask('until-put lamp red'), 'yes')
    expect(program.ask('get lamp'), 'red')
    expect(program.ask('large lamp 40000'), 'no')
    expect(program.ask('get lamp'), 'none')
    expect(program.ask('fill'), 'good')
    expect(program.ask('again'), 'good')


def main():
    with own_server() as server:
        server.start()
        program = Program(sys.argv[1], '127.0.0.1:%d' % server.port)
        try:
            talk(server, program)
            assert program.end() == 0, 'the program failed'
        finally:
            program.child.kill()
    return 0


if __name__ == '__main__':
    sys.exit(main())
