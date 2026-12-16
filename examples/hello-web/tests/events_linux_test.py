#!/usr/bin/env python3
"""hello_web_events (tests/events_app.cpp) as a Linux process on the Linux web host (ctest
hello_web_events_linux), in an unprivileged network namespace: a program that passes
web::https and web::event_log but not web::ntp, so the host's realtime clock is its Date
source.

1. the process prints its serving lines on --port 8080 and --https-port 8443;
2. GET / is the greeting over HTTP and over HTTPS (TLS 1.3, the chain verified to the root
   in CA for vtr.local), each with a Date field within a minute of the system's time;
3. SIGTERM: the process exits 0, and stderr (the event log) has a line for each request
   and the TLS handshake.

usage: events_linux_test.py BINARY CA
"""
import os
import re
import signal
import ssl
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, '..', '..', '..'))
sys.path.insert(0, os.path.join(ROOT, 'tools', 'netns'))
sys.path.insert(0, HERE)
import netns  # noqa: E402
from hello_linux_test import date_problem, get  # noqa: E402

# The event log's lines on stderr (plain: a pipe), as hello_linux_test.py's PLAIN_LINES.
LOG_LINES = [
    r'^\+\d+\.\d{3} I http 127\.0\.0\.1 GET / HTTP/1\.1 200 ',
    r'^\+\d+\.\d{3} I tls  handshake, ALPN \(none\)$',
]


def main():
    binary, ca = sys.argv[1], sys.argv[2]
    tls = ssl.create_default_context(cafile=ca)
    tls.minimum_version = ssl.TLSVersion.TLSv1_3
    netns.reexec_in_netns()
    netns.sh('ip', 'link', 'set', 'lo', 'up')
    proc = subprocess.Popen([binary, '--port', '8080', '--https-port', '8443'],
                            stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    problem = None
    try:
        wanted = ['serving on http://127.0.0.1:8080/', 'serving on https://127.0.0.1:8443/']
        seen = [proc.stdout.readline().strip() for _ in wanted]
        if seen != wanted:
            raise RuntimeError('output %r, wanted %r' % (seen, wanted))
        for port, scheme in ((8080, None), (8443, tls)):
            name = 'https' if scheme else 'http'
            status, body, date = get(port, '/', scheme)
            if status != 200 or body != 'Hello from vtr!\n':
                raise RuntimeError('GET / (%s): %r' % (name, (status, body)))
            dated = date_problem(date)
            if dated:
                raise RuntimeError('GET / (%s): %s' % (name, dated))
            print('events_linux: GET / 200 (%s), Date %s' % (name, date))
        proc.send_signal(signal.SIGTERM)
        code = proc.wait(timeout=10)
        if code != 0:
            raise RuntimeError('exit status %d after SIGTERM, wanted 0' % code)
        lines = proc.stderr.read().splitlines()
        for want in LOG_LINES:
            if not any(re.match(want, line) for line in lines):
                raise RuntimeError('no log line matching %r in %r' % (want, lines[-20:]))
        print('events_linux: the event log has the requests and the handshake')
    except (RuntimeError, subprocess.TimeoutExpired) as e:
        problem = str(e)
    finally:
        if proc.poll() is None:
            proc.kill()
            proc.wait()
    if problem:
        sys.exit('events_linux FAILED: ' + problem)
    print('events_linux ok')


if __name__ == '__main__':
    main()
