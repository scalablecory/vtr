"""A memcached for one test alone, on 127.0.0.1, for the examples and memcached_peer_test: the
benchmark suite's program (benchmarks/suite/database.py). It keeps nothing on the disk, and ends
with this process, however that ends.
"""
import contextlib
import os
import signal
import socket
import subprocess
import sys
import time

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), '../../../..')
sys.path.insert(0, os.path.join(ROOT, 'benchmarks/suite'))
LONGEST = 30  # seconds, of what takes milliseconds


class Server:
    """One that can be stopped and started again, on the same port."""

    def __init__(self, program, libraries, port):
        self.program = program
        self.environment = {**os.environ, 'LD_LIBRARY_PATH': libraries}
        self.port = port
        self.process = None

    def start(self, *options):
        self.process = subprocess.Popen(
            [self.program, '-l', '127.0.0.1', '-p', str(self.port), '-U', '0', '-t', '2',
             *options], env=self.environment, stdin=subprocess.DEVNULL)
        end = time.monotonic() + LONGEST
        while True:
            assert self.process.poll() is None, 'memcached ended at its start'
            try:
                socket.create_connection(('127.0.0.1', self.port), 1).close()
                return
            except OSError:
                assert time.monotonic() < end, 'memcached takes no connection'
                time.sleep(0.01)

    def pause(self):
        """It stands still when this returns: the signal alone reaches it some time later."""
        self.process.send_signal(signal.SIGSTOP)
        os.waitpid(self.process.pid, os.WUNTRACED)

    def go_on(self):
        self.process.send_signal(signal.SIGCONT)

    def stop(self):
        if self.process is not None:
            self.process.kill()
            self.process.wait(LONGEST)
            self.process = None


@contextlib.contextmanager
def own_server():
    """Gives it, not started yet. Ends the program with 77, skipped, where memcached is not
    there."""
    try:
        import database
        both = database.Databases()
    except ImportError as why:
        print('SKIP: %s' % why, flush=True)
        sys.exit(77)
    except database.Missing as why:
        print('SKIP: %s' % why, flush=True)
        sys.exit(77)
    signal.signal(signal.SIGTERM, lambda *_: sys.exit(1))
    server = Server(both.memcached_program, both.libraries, both.memcached)
    try:
        yield server
    finally:
        server.stop()
