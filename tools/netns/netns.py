"""Helpers for network tests in an unprivileged user+network namespace.

Call reexec_in_netns() first thing in a test script; it re-executes the script under
`unshare -Urn` (root inside the namespace, nothing outside). Then build the topology with
the functions below. See CLAUDE.md for the background.
"""
import os
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))


def reexec_in_netns():
    if os.environ.get('VTR_IN_NETNS') != '1':
        env = dict(os.environ, VTR_IN_NETNS='1')
        os.execvpe('unshare', ['unshare', '-Urn', sys.executable] + sys.argv, env)


def sh(*cmd):
    subprocess.run(cmd, check=True)


def setup_tap(name='tap0', addr='192.168.100.1/24', multicast=True):
    sh('ip', 'link', 'set', 'lo', 'up')
    sh('ip', 'tuntap', 'add', 'dev', name, 'mode', 'tap')
    sh('ip', 'addr', 'add', addr, 'dev', name)
    sh('ip', 'link', 'set', name, 'up')
    if multicast:
        sh('ip', 'route', 'add', '224.0.0.0/4', 'dev', name)


def setup_dummy(name='eth0', addr='192.168.100.1/24', multicast=True):
    sh('ip', 'link', 'set', 'lo', 'up')
    sh('ip', 'link', 'add', name, 'type', 'dummy')
    sh('ip', 'addr', 'add', addr, 'dev', name)
    sh('ip', 'link', 'set', name, 'up', 'multicast', 'on')
    if multicast:
        sh('ip', 'route', 'add', '224.0.0.0/4', 'dev', name)


def _shim(tmp):
    so = os.path.join(tmp, 'nosetgroups.so')
    subprocess.run(['cc', '-shared', '-fPIC', '-o', so, os.path.join(HERE, 'nosetgroups.c')],
                   check=True)
    return so


class Dnsmasq:
    """dnsmasq as DHCP server only (no DNS), bound to one interface."""

    def __init__(self, iface='tap0', range_='192.168.100.50,192.168.100.99', lease='2m',
                 extra=()):
        self.tmp = tempfile.mkdtemp(prefix='vtr-dnsmasq-')
        self.log = os.path.join(self.tmp, 'dnsmasq.log')
        env = dict(os.environ, LD_PRELOAD=_shim(self.tmp))
        self.proc = subprocess.Popen(
            ['dnsmasq', '--user=root', '--group=root', '--port=0', '--conf-file=/dev/null',
             '--interface=' + iface, '--bind-interfaces', '--keep-in-foreground',
             '--dhcp-range=%s,%s' % (range_, lease), '--dhcp-authoritative',
             '--pid-file=' + os.path.join(self.tmp, 'pid'),
             '--dhcp-leasefile=' + os.path.join(self.tmp, 'leases'),
             '--log-dhcp', '--log-facility=' + self.log] + list(extra), env=env)
        time.sleep(0.3)
        if self.proc.poll() is not None:
            raise RuntimeError('dnsmasq failed to start: ' + self.read_log())

    def read_log(self):
        try:
            return open(self.log).read()
        except OSError:
            return ''

    def stop(self):
        if self.proc.poll() is None:
            self.proc.terminate()
            self.proc.wait()
