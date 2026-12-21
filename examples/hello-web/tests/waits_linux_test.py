#!/usr/bin/env python3
"""hello_web_waits (tests/waits_app.cpp) as a Linux process (ctest hello_web_waits_linux), in
a network namespace of its own: waits_client.py's checks over HTTP, HTTPS and HTTP/2, then
SIGTERM while a connection waits for a buffer: the process exits 0, the connection closed
without a response.

usage: waits_linux_test.py BINARY CA|--plain   (--plain: the program without HTTPS)
"""
import os
import signal
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, '..', '..', '..', 'tools', 'netns'))
sys.path.insert(0, HERE)
import netns  # noqa: E402
import waits_client  # noqa: E402


def check_stop(host, process):
    held = [host.open() for _ in range(waits_client.REQUESTS)]
    time.sleep(0.5)
    waiting = host.open(waits_client.GET % waits_client.CLOSE)
    waits_client.silent(waiting, 1, 'a connection before SIGTERM')
    process.send_signal(signal.SIGTERM)
    code = process.wait(timeout=10)
    if code != 0:
        raise RuntimeError('exit status %d after SIGTERM, wanted 0' % code)
    waits_client.unanswered(waiting, 5, 'a connection waiting at the stop')
    for s in held:
        s.close()
    print('waits: SIGTERM while waiting: exit 0, the connection closed unanswered')


def main():
    binary, ca = sys.argv[1], None if sys.argv[2] == '--plain' else sys.argv[2]
    netns.reexec_in_netns()
    netns.sh('ip', 'link', 'set', 'lo', 'up')
    wanted = ['serving on http://127.0.0.1:8080/']
    wanted += ['serving on https://127.0.0.1:8443/'] if ca else []
    started = time.monotonic()
    process = subprocess.Popen([binary, '--port', '8080', '--https-port', '8443'],
                               stdout=subprocess.PIPE, text=True)
    try:
        for want in wanted:
            line = process.stdout.readline().strip()
            if line != want:
                raise RuntimeError('output %r, wanted %r' % (line, want))
        host = waits_client.Host('127.0.0.1', 8080, 8443, ca)
        waits_client.exercise(host)
        check_stop(host, process)
    finally:
        if process.poll() is None:
            process.kill()
            process.wait()
    print('waits_linux ok: %.1f s' % (time.monotonic() - started))


if __name__ == '__main__':
    main()
