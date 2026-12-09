#!/usr/bin/env python3
"""HTTP/1.1 server, small fixed response: vtr against a minimal epoll server and nginx
(decision 0030), with wrk, at 1, 2, 4 and 8 executors and 1, 8, 64 and 256 connections.

Runs in a user + network namespace (loopback only; the web app's mDNS socket would meet
the host's avahi otherwise). The vtr side is the web app's Linux sockets build at one
executor and examples/multicore-http above it, from build/linux-clang (optimized). Servers
are pinned to the first CPUs, wrk to the others; where they must share, the overlap is
printed. nginx runs when installed (worker_processes = executors, access_log off,
keep-alive on, sendfile off); otherwise its rows say so.

Usage: run.py [--runs N] [--seconds S] [--executors 1,2,4,8] [--connections 1,8,64,256]
Output: one line per (server, executors, connections, run); also build/compare/http-server.txt.
"""
import argparse
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(ROOT, 'tools', 'netns'))
import netns  # noqa: E402

OUT = os.path.join(ROOT, 'build', 'compare')
BUILD = os.path.join(ROOT, 'build', 'linux-clang', 'vtr')
PORT = 18080


def cpus(n, start=0):
    total = os.cpu_count() or 1
    return [(start + i) % total for i in range(n)]


def start(cmd, server_cpus):
    p = subprocess.Popen(['taskset', '-c', ','.join(map(str, server_cpus))] + cmd,
                         stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    for _ in range(50):  # until it answers
        if subprocess.run(['curl', '-s', '-o', '/dev/null', 'http://127.0.0.1:%d/' % PORT],
                          timeout=2).returncode == 0:
            return p
        time.sleep(0.1)
    p.kill()
    raise RuntimeError('server did not start: %s' % ' '.join(cmd))


def wrk(connections, seconds, load_cpus):
    threads = max(1, min(connections, len(load_cpus)))
    out = subprocess.run(['taskset', '-c', ','.join(map(str, load_cpus)), 'wrk', '-t',
                          str(threads), '-c', str(connections), '-d', '%ds' % seconds,
                          '--latency', 'http://127.0.0.1:%d/' % PORT],
                         capture_output=True, text=True).stdout
    rps = re.search(r'Requests/sec:\s+([0-9.]+)', out)
    pct = dict(re.findall(r'^\s+(50|99)%\s+([0-9.]+\w+)', out, re.M))
    return (float(rps.group(1)) if rps else 0.0, pct.get('50', '?'), pct.get('99', '?'))


def nginx_conf(tmp, executors, body):
    conf = os.path.join(tmp, 'nginx.conf')
    with open(conf, 'w') as f:
        f.write('worker_processes %d;\ndaemon off;\npid %s/nginx.pid;\nerror_log %s/error.log;\n'
                'events { worker_connections 4096; }\nhttp { access_log off; sendfile off;\n'
                '  keepalive_requests 1000000; default_type "text/plain; charset=utf-8";\n'
                '  server { listen 127.0.0.1:%d reuseport; location / { return 200 "%s"; } } }\n'
                % (executors, tmp, tmp, PORT, 'x' * body))
    return conf


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--runs', type=int, default=5)
    ap.add_argument('--seconds', type=int, default=10)
    ap.add_argument('--executors', default='1,2,4,8')
    ap.add_argument('--connections', default='1,8,64,256')
    a = ap.parse_args()
    netns.reexec_in_netns()
    netns.sh('ip', 'link', 'set', 'lo', 'up')
    os.makedirs(OUT, exist_ok=True)
    epoll = os.path.join(OUT, 'epoll_server')
    subprocess.run(['gcc-14', '-O2', '-pthread', os.path.join(HERE, 'epoll_server.c'), '-o',
                    epoll], check=True)
    nginx = shutil.which('nginx')
    total = os.cpu_count() or 1
    rows = []
    for e in (int(x) for x in a.executors.split(',')):
        body = 87 if e == 1 else 18  # the web app's greeting; the multicore example's
        vtr_cmd = ([os.path.join(BUILD, 'web-app', 'web_app_linux'), '--interface', 'lo',
                    '--port', str(PORT)] if e == 1 else
                   [os.path.join(BUILD, 'multicore-http', 'multicore_http'), '--cores', str(e),
                    '--port', str(PORT)])
        servers = [('vtr', vtr_cmd), ('epoll', [epoll, str(PORT), str(e), str(body)])]
        tmp = tempfile.mkdtemp()
        servers.append(('nginx', [nginx, '-c', nginx_conf(tmp, e, body)] if nginx else None))
        server_cpus = cpus(e)
        load_cpus = cpus(max(1, total - e), e) if total > e else cpus(1)
        overlap = sorted(set(server_cpus) & set(load_cpus))
        for name, cmd in servers:
            if cmd is None:
                rows.append('%-6s executors %d: not installed (skipped)' % (name, e))
                print(rows[-1])
                continue
            p = start(cmd, server_cpus)
            try:
                for c in (int(x) for x in a.connections.split(',')):
                    for r in range(a.runs):
                        rps, p50, p99 = wrk(c, a.seconds, load_cpus)
                        rows.append('%-6s executors %d connections %3d run %d: %10.0f req/s  '
                                    'p50 %s  p99 %s%s' % (name, e, c, r + 1, rps, p50, p99,
                                                         '  (load shares CPUs %s)' % overlap
                                                         if overlap else ''))
                        print(rows[-1], flush=True)
            finally:
                p.terminate()
                p.wait(timeout=10)
        shutil.rmtree(tmp, ignore_errors=True)
    with open(os.path.join(OUT, 'http-server.txt'), 'w') as f:
        f.write('\n'.join(rows) + '\n')
    return 0


if __name__ == '__main__':
    sys.exit(main())
