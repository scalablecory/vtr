#!/usr/bin/env python3
"""Network debugging lab: run one M1-style composition in an unprivileged network
namespace, optionally capture packets, run commands against it, and keep the artifacts.

  tools/netns/m1_lab.py --image build/kvm-x86_64/vtr/web-app/web_app_uefi.img [options]
  tools/netns/m1_lab.py --tap-binary build/linux-gcc/vtr/web-app/web_app_tap [options]
  tools/netns/m1_lab.py --sockets-binary build/linux-gcc/vtr/web-app/web_app_linux [options]

Options:
  --capture            tcpdump every interface into capture.pcap (and capture.txt)
  --run CMD            shell command run after the name resolves; {addr} and {name} are
                       substituted; repeatable, run in order
  --run-timeout SECS   limit for each --run command (default 60)
  --hold SECONDS       keep everything running this long after the commands (timers,
                       DHCP renewals: use a short --lease)
  --lease TIME         dnsmasq lease time (default 2m; dnsmasq's minimum)
  --name NAME          mDNS host label (default vtr)
  --no-resolve         do not wait for mDNS; run commands after --hold-before seconds
  --out DIR            artifact directory (default build/lab/<time>)

Output: one `[ok]`/`[FAIL]` line per step with seconds since start, each command's
first lines of output, and the artifact list. The exit status is 0 only if every step
and command succeeded. Artifacts: target.log (timestamped serial or process output),
dnsmasq.log, capture.pcap and capture.txt.
"""
import argparse
import os
import shutil
import subprocess
import sys
import threading
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, '..', '..'))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(ROOT, 'tools', 'test-runner'))
import netns  # noqa: E402
import qemu_run  # noqa: E402

HOST_ADDR = '192.168.100.1'
GUEST_MAC = '02:76:74:72:00:02'
START = time.monotonic()


def stamp():
    return '%7.2f' % (time.monotonic() - START)


def step(ok, what, detail=()):
    print('[%s] %s %s' % ('ok' if ok else 'FAIL', stamp(), what))
    for line in detail:
        print('      ' + line)
    sys.stdout.flush()
    return ok


class Target:
    """The composition under test, its output copied to target.log with timestamps."""

    def __init__(self, cmd, log_path):
        self.log = open(log_path, 'w')
        self.proc = subprocess.Popen(cmd, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                                     stderr=subprocess.STDOUT)
        self.reader = threading.Thread(target=self._copy, daemon=True)
        self.reader.start()

    def _copy(self):
        for raw in iter(self.proc.stdout.readline, b''):
            self.log.write('[%s] %s' % (stamp(), raw.decode('utf-8', 'replace')))
            self.log.flush()

    def stop(self):
        if self.proc.poll() is None:
            self.proc.terminate()
            try:
                self.proc.wait(5)
            except subprocess.TimeoutExpired:
                self.proc.kill()
                self.proc.wait()
        self.reader.join(2)
        self.log.close()


def tail(path, n):
    try:
        with open(path, errors='replace') as f:
            return [l.rstrip('\n') for l in f.readlines()[-n:]]
    except OSError:
        return []


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0],
                                 formatter_class=argparse.RawDescriptionHelpFormatter,
                                 epilog=__doc__.split('\n\n', 1)[1])
    kind = ap.add_mutually_exclusive_group(required=True)
    kind.add_argument('--image')
    kind.add_argument('--tap-binary')
    kind.add_argument('--sockets-binary')
    ap.add_argument('--capture', action='store_true')
    ap.add_argument('--run', action='append', default=[])
    ap.add_argument('--hold', type=float, default=0)
    ap.add_argument('--hold-before', type=float, default=3)
    ap.add_argument('--lease', default='2m')
    ap.add_argument('--name', default='vtr')
    ap.add_argument('--no-resolve', action='store_true')
    ap.add_argument('--resolve-timeout', type=float, default=60)
    ap.add_argument('--lines', type=int, default=15, help='output lines shown per command')
    ap.add_argument('--run-timeout', type=float, default=60,
                    help='seconds each --run command may take')
    ap.add_argument('--out')
    args = ap.parse_args()

    if os.environ.get('VTR_IN_NETNS') != '1':
        out = os.path.abspath(args.out or os.path.join(
            ROOT, 'build', 'lab', time.strftime('%Y%m%d-%H%M%S')))
        os.makedirs(out, exist_ok=True)
        os.environ['VTR_LAB_OUT'] = out
        for k in ('image', 'tap_binary', 'sockets_binary'):
            v = getattr(args, k)
            if v and not os.path.exists(v):
                sys.exit('m1_lab: %s does not exist (build it first)' % v)
    netns.reexec_in_netns()
    out = os.environ['VTR_LAB_OUT']
    ok = True
    target = dns = cap = None
    try:
        if args.sockets_binary:
            netns.setup_dummy('eth0', HOST_ADDR + '/24')
            iface = 'eth0'
        else:
            netns.setup_tap('tap0', HOST_ADDR + '/24')
            iface = 'tap0'
            dns = netns.Dnsmasq('tap0', lease=args.lease)
        try:  # no unsolicited IPv6 traffic in captures
            with open('/proc/sys/net/ipv6/conf/%s/disable_ipv6' % iface, 'w') as f:
                f.write('1')
        except OSError:
            pass
        step(True, 'namespace: %s %s/24%s' % (iface, HOST_ADDR, ', dnsmasq' if dns else ''))

        if args.capture:
            cap = subprocess.Popen(['tcpdump', '-Z', 'root', '-i', 'any', '-U', '-n', '-w',
                                    os.path.join(out, 'capture.pcap')],
                                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            time.sleep(0.5)
            step(cap.poll() is None, 'tcpdump on all interfaces')

        log = os.path.join(out, 'target.log')
        if args.image:
            vars_copy = os.path.join(out, 'vars.fd')
            img_copy = os.path.join(out, 'esp.img')
            shutil.copy(qemu_run.OVMF_VARS, vars_copy)
            shutil.copy(args.image, img_copy)
            cmd = qemu_run.qemu_command(img_copy, vars_copy,
                                        netdev='tap,id=n0,ifname=tap0,script=no,downscript=no',
                                        mac=GUEST_MAC)
        else:
            binary = os.path.abspath(args.tap_binary or args.sockets_binary)
            cmd = [binary, '--interface', iface, '--port', '80', '--hostname', args.name]
        target = Target(cmd, log)
        step(True, 'started %s' % os.path.basename(cmd[0]))

        addr = None
        if args.no_resolve:
            time.sleep(args.hold_before)
        else:
            try:
                addr = netns.resolve(args.name, time.time() + args.resolve_timeout)
                step(True, 'resolved %s.local -> %s' % (args.name, addr))
            except RuntimeError as e:
                ok = step(False, str(e), ['target.log tail:'] + tail(log, 12))
        if target.proc.poll() is not None:
            ok = step(False, 'target exited with status %d' % target.proc.returncode,
                      tail(log, 12))

        if ok:
            for c in args.run:
                c = c.replace('{addr}', addr or '').replace('{name}', args.name)
                t0 = time.monotonic()
                try:
                    r = subprocess.run(c, shell=True, capture_output=True, text=True,
                                       timeout=args.run_timeout)
                    lines = (r.stdout + r.stderr).splitlines()
                    status = r.returncode
                except subprocess.TimeoutExpired as e:
                    partial = e.stdout or ''
                    if isinstance(partial, bytes):
                        partial = partial.decode(errors='replace')
                    lines = partial.splitlines() + ['timed out after %g s' % args.run_timeout]
                    status = 124
                shown = lines[:args.lines] + (
                    ['... %d more lines' % (len(lines) - args.lines)]
                    if len(lines) > args.lines else [])
                ok &= step(status == 0, '$ %s (exit %d, %.1f s)'
                           % (c, status, time.monotonic() - t0), shown)

        if args.hold:
            time.sleep(args.hold)
            step(target.proc.poll() is None, 'held %.0f s' % args.hold)
    finally:
        if target:
            target.stop()
        if cap:
            cap.terminate()
            cap.wait()
            with open(os.path.join(out, 'capture.txt'), 'w') as f:
                subprocess.run(['tcpdump', '-Z', 'root', '-n', '-tt', '-r',
                                os.path.join(out, 'capture.pcap')],
                               stdout=f, stderr=subprocess.DEVNULL)
        if dns:
            with open(os.path.join(out, 'dnsmasq.log'), 'w') as f:
                f.write(dns.read_log())
            dns.stop()
    print('artifacts: %s' % os.path.relpath(out, ROOT))
    for name in sorted(os.listdir(out)):
        if name not in ('vars.fd', 'esp.img'):
            print('  %s (%d bytes)' % (name, os.path.getsize(os.path.join(out, name))))
    return 0 if ok else 1


if __name__ == '__main__':
    sys.exit(main())
