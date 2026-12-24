#!/usr/bin/env python3
"""The Linux host refusing credentials whose leaf does not cover the mDNS name (ctest
hello_web_uncovered_linux): tests/events_app.cpp built with HELLO_EVENTS_UNCOVERED passes
web::https given the web-app's test credentials (a leaf for vtr.local) and
web::mdns("uncovered"), so at start the host panics (web_host::require_leaf_covers, as the
simulated and UEFI hosts do): the process ends by SIGABRT within STARTS_WITHIN seconds, its
stderr has the panic's line, and it never serves HTTPS. In an unprivileged network
namespace, so its ports are its own.

usage: uncovered_linux_test.py BINARY
"""
import os
import signal
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, '..', '..', '..'))
sys.path.insert(0, os.path.join(ROOT, 'tools', 'netns'))
import netns  # noqa: E402

STARTS_WITHIN = 20  # seconds; the panic comes before the HTTPS listener
# vtr::panic's hosted line (libraries/core/core/include/vtr/core/panic.hpp) with
# require_leaf_covers's message (platforms/web-host/common/include/vtr/web_host/https.hpp):
# change both.
PANIC = ('vtr panic: web host: the certificate does not cover the mDNS name '
         '(<label>.local) (')
SERVING_HTTPS = 'serving on https://'


def main():
    binary = sys.argv[1]
    netns.reexec_in_netns()
    netns.sh('ip', 'link', 'set', 'lo', 'up')
    r = subprocess.run([binary, '--port', '8080', '--https-port', '8443'],
                       capture_output=True, text=True, timeout=STARTS_WITHIN)
    problems = []
    if r.returncode != -signal.SIGABRT:
        problems.append('exit status %d, wanted SIGABRT (%d)' % (r.returncode, -signal.SIGABRT))
    if not any(line.startswith(PANIC) for line in r.stderr.splitlines()):
        problems.append('no line starting %r on stderr: %r' % (PANIC, r.stderr[-2000:]))
    if SERVING_HTTPS in r.stdout:
        problems.append('it served HTTPS: %r' % r.stdout)
    if problems:
        sys.exit('uncovered_linux FAILED: ' + '; '.join(problems))
    print('uncovered_linux: the host panicked at start, the leaf not covering uncovered.local')
    print('uncovered_linux ok')


if __name__ == '__main__':
    main()
