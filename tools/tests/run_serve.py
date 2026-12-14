#!/usr/bin/env python3
"""tools/run.py end to end (ctest run_serve_uefi, hello_web_serve_uefi), in two runs of
`run.py APP --host HOST --no-build` on a free loopback port:

1. Ctrl-C: once qemu_run prints the ready URL, GET / through QEMU's forwarded port must
   return a body holding the expected text; then SIGINT to the run's process group, as a terminal's Ctrl-C,
   must end it with status 0, report the stop, and leave the port closed (the guest is
   gone).
2. A killed runner: as soon as the forwarded port accepts (QEMU is up), SIGKILL to
   qemu_run alone; the guest must follow it (the port closes) within a few seconds.

usage: run_serve.py --host uefi-x86_64 --build-dir BUILD_DIR [--app APP] [--expect TEXT]
                    [--deadline S]
"""
import argparse
import http.client
import os
import signal
import socket
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, '..', '..'))
sys.path.insert(0, os.path.join(ROOT, 'tools', 'test-runner'))
sys.path.insert(0, os.path.join(ROOT, 'tools'))
import qemu_run  # noqa: E402
import run  # noqa: E402


def greeting(port):
    """The body of GET / on the loopback port, or None while nothing answers."""
    c = http.client.HTTPConnection('127.0.0.1', port, timeout=3)
    try:
        c.request('GET', '/')
        r = c.getresponse()
        return r.read().decode('utf-8', 'replace') if r.status == 200 else None
    except (OSError, http.client.HTTPException):
        return None
    finally:
        c.close()


def accepts(port):
    try:
        socket.create_connection(('127.0.0.1', port), timeout=2).close()
        return True
    except OSError:
        return False


def wait_until(predicate, seconds):
    deadline = time.monotonic() + seconds
    while time.monotonic() < deadline:
        if predicate():
            return True
        time.sleep(0.2)
    return predicate()


def start(args, port, out):
    # Its own process group, as a shell job has: killpg then reaches exactly what a
    # terminal's Ctrl-C would.
    return subprocess.Popen([sys.executable, os.path.join(ROOT, 'tools', 'run.py'), args.app,
                             '--host', args.host, '--port', str(port), '--no-build',
                             '--build-dir', args.build_dir],
                            stdout=out, stderr=subprocess.STDOUT, process_group=0)


def output(out):
    out.seek(0)
    return out.read()


def ctrl_c(args):
    """Run 1; returns a problem or None, and the output."""
    port = run.free_port()
    out = qemu_run.output_file()
    proc = start(args, port, out)
    started = time.monotonic()
    ready = 'qemu_run: ready: http://127.0.0.1:%d/' % port
    try:
        if not wait_until(lambda: ready in output(out) or proc.poll() is not None,
                          args.deadline) or ready not in output(out):
            return 'no %r within %.0f s' % (ready, args.deadline), output(out)
        body = greeting(port)
        if body is None or args.expect not in body:
            return 'no greeting on port %d after the ready line: %r' % (port, body), output(out)
        print('run_serve: GET / answered after %.1f s' % (time.monotonic() - started))
        os.killpg(proc.pid, signal.SIGINT)
        try:
            status = proc.wait(15)
        except subprocess.TimeoutExpired:
            status = None
        if status != 0:
            return 'run.py did not stop with status 0 on Ctrl-C: %r' % status, output(out)
        if 'qemu_run: stopped' not in output(out):
            return 'qemu_run did not report the stop', output(out)
        if accepts(port):
            return 'port %d still accepts after the stop' % port, output(out)
        return None, output(out)
    finally:
        if proc.poll() is None:
            os.killpg(proc.pid, signal.SIGKILL)
            proc.wait()
        kill_guests(port)


def killed(args):
    """Run 2; returns a problem or None, and the output."""
    port = run.free_port()
    out = qemu_run.output_file()
    proc = start(args, port, out)
    try:
        if not wait_until(lambda: accepts(port), 15):
            return 'QEMU never opened the forwarded port %d' % port, output(out)
        proc.kill()  # qemu_run alone: its guest is in a process group of its own
        proc.wait()
        if not wait_until(lambda: not accepts(port), 5):
            orphans = kill_guests(port)
            return 'the guest outlived its killed qemu_run (port %d open; killed %s)' % (
                port, orphans), output(out)
        return None, output(out)
    finally:
        if proc.poll() is None:
            os.killpg(proc.pid, signal.SIGKILL)
            proc.wait()
        kill_guests(port)


def kill_guests(port):
    """Kills any QEMU still forwarding `port` (an orphan a failure left), so a failing run
    leaves no guest behind; returns their process ids."""
    mark = b'hostfwd=tcp:127.0.0.1:%d-' % port
    found = []
    for pid in filter(str.isdigit, os.listdir('/proc')):
        try:
            with open('/proc/%s/cmdline' % pid, 'rb') as f:
                if mark in f.read():
                    os.kill(int(pid), signal.SIGKILL)
                    found.append(int(pid))
        except OSError:
            pass
    return found


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--host', default='uefi-x86_64')
    ap.add_argument('--app', default='web-app', help="an application of tools/run_apps.json")
    ap.add_argument('--expect', default='Hello from vtr!', help="text GET /'s body holds")
    ap.add_argument('--build-dir', required=True)
    ap.add_argument('--deadline', type=float, default=40)
    args = ap.parse_args()
    started = time.monotonic()
    for name, step in (('ctrl-c', ctrl_c), ('killed runner', killed)):
        problem, text = step(args)
        if problem:
            sys.stdout.write(text)
            sys.exit('run_serve FAILED (%s): %s' % (name, problem))
        print('run_serve: %s ok at %.1f s' % (name, time.monotonic() - started))
    print('run_serve ok: %s %s' % (args.app, args.host))


if __name__ == '__main__':
    main()
