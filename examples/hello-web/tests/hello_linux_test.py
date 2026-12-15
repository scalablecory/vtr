#!/usr/bin/env python3
"""hello-web as a Linux process on the Linux web host (ctest hello_web_linux and
hello_web_https_linux), in an unprivileged network namespace so its ports are its own:

1. the process prints its serving line(s) on --port 8080 (and --https-port 8443);
2. GET / is the greeting, GET /items/1 an item, GET /items/9 404, over HTTP, each with a
   Date field (an IMF-fixdate within a minute of now: the host's realtime clock);
3. with --https CA: the same three, Date included, over HTTPS on 8443 (TLS 1.3, the chain verified to the
   root in CA for vtr.local), from the same table;
4. GET /fail and /fail/plain are 500: hello_web's error page (the exception and the trace
   of its throw by function name), hello_web_https's bare 500 (it does not opt in); then
   GET / is still served;
5. SIGTERM: the process exits 0.

/now is not asked: the namespace has no name server.

usage: hello_linux_test.py BINARY [--https CA]
"""
import datetime
import email.utils
import http.client
import os
import signal
import socket
import ssl
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, '..', '..', '..'))
sys.path.insert(0, os.path.join(ROOT, 'tools', 'netns'))
import netns  # noqa: E402

CHECKS = [('/', 200, 'Hello from vtr!\n'), ('/items/1', 200, 'serve'), ('/items/9', 404, None)]


def date_problem(value):
    """Why a Date field value is not an IMF-fixdate within a minute of now (RFC 9110
    5.6.7, 6.6.1), or None."""
    if value is None:
        return 'no Date field'
    try:
        sent = email.utils.parsedate_to_datetime(value)
    except (TypeError, ValueError):
        return 'Date %r does not parse' % value
    if not value.endswith(' GMT') or len(value) != 29:
        return 'Date %r is not an IMF-fixdate' % value
    skew = abs((sent - datetime.datetime.now(datetime.timezone.utc)).total_seconds())
    if skew > 60:
        return 'Date %r is %d s from now' % (value, skew)
    return None


def get(port, path, tls=None):
    """(status, body, Date field) of GET path on 127.0.0.1, over HTTPS when `tls` is an ssl
    context, or (None, error, None)."""
    if tls is None:
        c = http.client.HTTPConnection('127.0.0.1', port, timeout=10)
    else:
        c = http.client.HTTPSConnection('127.0.0.1', port, timeout=10, context=tls)
    try:
        if tls is not None:
            # The certificate is for vtr.local: connect to the address, verify that name.
            raw = socket.create_connection(('127.0.0.1', port), timeout=10)
            c.sock = tls.wrap_socket(raw, server_hostname='vtr.local')
        c.request('GET', path, headers={'Host': 'vtr.local'})
        r = c.getresponse()
        return r.status, r.read().decode('utf-8', 'replace'), r.getheader('Date')
    except (OSError, http.client.HTTPException) as e:
        return None, str(e), None
    finally:
        c.close()


# What hello_web's error page holds for each failing route: the exception, and its trace
# naming the throw and the handler (the process exports its symbols). /fail raises a
# vtr::failure; /fail/plain throws the application's own exception, traced as well. A part
# that is a tuple is met by any of its forms: the raise is demangled when built by GCC 14,
# but shown mangled when built by Clang 20, whose constrained-parameter mangling (`Tk`) the
# toolchain's demangler (GCC 14's libstdc++) refuses, and the page then shows the symbol
# as it is.
RAISE_FRAME = ('vtr::raise&lt;vtr::state_conflict&gt;(vtr::errc)+0x',
               '_ZN3vtr5raiseITkNS_12failure_kindENS_14state_conflictEEEvNS_4errcE+0x')
FAIL_PAGES = [
    ('/fail', ('<title>500 Internal Server Error</title>', 'exception: vtr::state_conflict',
               'what: closed', RAISE_FRAME, ' fail()+0x')),
    ('/fail/plain', ('<title>500 Internal Server Error</title>', 'exception: oops',
                     'trace (the throw first):\n  #0 0x', ' fail_plain()+0x')),
]


def check_fail(error_page):
    """GET /fail and /fail/plain on 8080, each then GET / on a new connection: why it is
    wrong, or None. hello_web passes web::error_page: each 500 is the page (FAIL_PAGES).
    hello_web_https does not: a bare 500."""
    for path, parts in FAIL_PAGES:
        status, body, _ = get(8080, path)
        if status != 500:
            return 'GET %s: %r, wanted 500' % (path, status)
        if error_page:
            for part in parts:
                forms = part if isinstance(part, tuple) else (part,)
                if not any(form in body for form in forms):
                    return 'GET %s: the page lacks %r:\n%s' % (path, part, body)
        elif body:
            return 'GET %s: a body %r without the error page' % (path, body[:200])
        print('hello_linux: GET %s 500 (%s)' % (path, 'the page' if error_page else 'bare'))
        if get(8080, '/')[0] != 200:
            return 'GET / after %s: not 200' % path
    return None


def main():
    binary = sys.argv[1]
    tls = None
    if '--https' in sys.argv:
        tls = ssl.create_default_context(cafile=sys.argv[sys.argv.index('--https') + 1])
        tls.minimum_version = ssl.TLSVersion.TLSv1_3
    netns.reexec_in_netns()
    netns.sh('ip', 'link', 'set', 'lo', 'up')
    args = [binary, '--port', '8080']
    if tls is not None:
        args += ['--https-port', '8443']
    proc = subprocess.Popen(args, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    problem = None
    try:
        wanted = ['serving on http://127.0.0.1:8080/']
        if tls is not None:
            wanted.append('serving on https://127.0.0.1:8443/')
        seen = []
        while any(w not in seen for w in wanted) and len(seen) < 8:
            line = proc.stdout.readline()
            if not line:
                break
            seen.append(line.strip())
        if any(w not in seen for w in wanted):
            raise RuntimeError('output %r, wanted the lines %r' % (seen, wanted))
        ports = [(8080, None)] + ([] if tls is None else [(8443, tls)])
        for port, scheme in ports:
            name = 'https' if scheme else 'http'
            for path, status, body in CHECKS:
                got = get(port, path, scheme)
                if got[0] != status or (body is not None and got[1] != body):
                    raise RuntimeError('GET %s (%s): %r, wanted %r %r' %
                                       (path, name, got[:2], status, body))
                dated = date_problem(got[2])
                if dated:
                    raise RuntimeError('GET %s (%s): %s' % (path, name, dated))
                print('hello_linux: GET %s %d (%s)' % (path, status, name))
        fail_problem = check_fail(tls is None)
        if fail_problem:
            raise RuntimeError(fail_problem)
        proc.send_signal(signal.SIGTERM)
        code = proc.wait(timeout=10)
        if code != 0:
            raise RuntimeError('exit status %d after SIGTERM, wanted 0' % code)
    except (RuntimeError, subprocess.TimeoutExpired) as e:
        problem = str(e)
    finally:
        if proc.poll() is None:
            proc.kill()
            proc.wait()
    if problem:
        sys.stdout.write(proc.stdout.read()[-2000:])
        sys.exit('hello_linux FAILED: ' + problem)
    print('hello_linux ok')


if __name__ == '__main__':
    main()
