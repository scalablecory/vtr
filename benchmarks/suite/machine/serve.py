#!/usr/bin/env python3
"""Runs one set of the databases inside their machine, by the suite's own database.py.

  serve.py SOCKET ADDRESS POSTGRES MEMCACHED

ADDRESS is the machine's own, on which both listen, at these two ports. Each connection to SOCKET
is one call: a line of JSON that names one of CALLS and has its arguments, and a line with what it
gave, or `why` it failed. It runs as a service of its own (there.py), so the databases go on when
the suite's connection breaks. Both end with it.
"""
import json
import os
import signal
import socket
import sys

import database

# What there.py may call, and what of its arguments a line can hold.
CALLS = ('start', 'stop', 'start_postgres', 'stop_postgres', 'start_memcached', 'stop_memcached',
         'send_signal', 'takes')


class Set:
    """The databases that one part of the suite has here."""

    def __init__(self, address, postgres, memcached):
        self.address, self.ports, self.its = address, (postgres, memcached), None

    def answer(self, line):
        call = json.loads(line)
        name = call.pop('call')
        if name not in CALLS:
            raise ValueError('no such call: ' + name)
        if name == 'start':
            if self.its:
                self.its.stop()
            self.its = database.Databases(**call)
            self.its.host = self.address
            self.its.postgres, self.its.memcached = self.ports
            call = {}
        try:
            return getattr(self.its, name)(**call)
        except BaseException:
            if name == 'start':
                self.its.stop()
            raise


def main():
    path, address, postgres, memcached = sys.argv[1:]
    signal.signal(signal.SIGTERM, lambda *_: sys.exit(0))
    databases = Set(address, int(postgres), int(memcached))
    with socket.socket(socket.AF_UNIX) as listener:
        listener.bind(path + '.new')
        os.chmod(path + '.new', 0o600)
        listener.listen()
        os.rename(path + '.new', path)  # who finds it can call
        try:
            while True:
                line, _ = listener.accept()
                with line, line.makefile('rw', encoding='utf-8') as file:
                    try:
                        out = {'gave': databases.answer(file.readline())}
                    except Exception as why:  # it is the caller's
                        out = {'why': '%s: %s' % (type(why).__name__, why)}
                    try:
                        file.write(json.dumps(out) + '\n')
                        file.flush()
                    except OSError:
                        pass  # the caller has gone; the next one is answered
        finally:
            if databases.its:
                databases.its.stop()


if __name__ == '__main__':
    main()
