"""The network lab of hello-web's tests on QEMU (hello_qemu_test.py, link_local_qemu_test.py,
serial_stall_qemu_test.py, events_qemu_test.py) and of tools/screenshots: a namespace with
tap0, dnsmasq and chronyd on it, the image's boot command, and its console, a file that is
read while the guest writes it.

    args = hello_lab.arguments(__doc__).parse_args()
    lab = hello_lab.Lab(ipv6=True)       # run again in a namespace; tap0, chronyd
    lab.start_dnsmasq()                  # DHCP, DNS and, with ipv6, RAs and DHCPv6
    out = lab.console(args.keep_console)
    guest = subprocess.Popen(hello_lab.boot_command(args.image, args.arch, lab.tmp,
                                                    cpu=args.cpu), stdout=out, ...)

The lab's dnsmasq offers an address at once (NO_PING): by default it first pings the address
for 3 s. With RAs and DHCPv6 it still pings, for until vtr::ntp's start is repaired the image
needs the delay: it learns DHCPv6's DNS server while duplicate address detection still holds
its SLAAC address (1 s), sends NTP's first request from its link-local address, which chronyd
here refuses, and with one reply of the first four missing has no time until the next poll,
64 s later. NO_PING there is that repair's regression test (plan/tools.md, J20).
"""
import argparse
import os
import re
import shutil
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, '..', '..', '..'))
sys.path[:0] = [HERE, os.path.join(ROOT, 'tools', 'netns'),
                os.path.join(ROOT, 'tools', 'test-runner')]
import log_lines  # noqa: E402
import netns  # noqa: E402
import ntp_peer  # noqa: E402
import qemu_run  # noqa: E402
import run_dir  # noqa: E402

HOST_ADDR = '192.168.100.1'
HOST_ADDR6 = 'fd00:76:74::1'  # a unique local prefix (RFC 4193) for the lab's /64
NET6 = 'fd00:76:74::/64'
MAC = '02:76:74:72:00:03'
NO_PING = '--no-ping'
SGR = re.compile(r'\x1b\[[0-9;]*m')
# dnsmasq's log line for each RA it sent, and how long after its start the first may come: it
# picks a moment within 5 s (its radv.c), and the rest is for a loaded machine.
RA_LINE = re.compile(r'RTR-ADVERT\(tap0\)')
FIRST_RA_S = 15.0


def rtc_option(text):
    """--rtc's value: ('none', WHY) or ('date', 'YYYY-MM-DD')."""
    if text.startswith('none:') and len(text) > len('none:'):
        return 'none', text[len('none:'):]
    if re.fullmatch(r'\d{4}-\d\d-\d\d', text):
        return 'date', text
    raise argparse.ArgumentTypeError('%r is neither none:WHY nor a date YYYY-MM-DD' % text)


def arguments(doc):
    """The parser of the options every one of these tests takes; DOC is the test's docstring.
    A test without a use for one takes it all the same, so that a board can pass its options
    to each (platforms/hyperv-x86_64/CMakeLists.txt)."""
    ap = argparse.ArgumentParser(description=doc, allow_abbrev=False,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('image')
    ap.add_argument('--arch', choices=('x86_64', 'aarch64'), default='x86_64')
    ap.add_argument('--cpu', help='QEMU\'s CPU model (default: the host\'s under KVM, else max)')
    ap.add_argument('--expect', action='append', default=[], metavar='TEXT',
                    help='on the console once the image is ready (repeatable)')
    ap.add_argument('--keep-console', metavar='FILE',
                    help='stream the console to FILE, which stays when the test passes too')
    ap.add_argument('--rtc', type=rtc_option, metavar='none:WHY|DATE',
                    help='none:WHY: the machine takes its time from its host, not the RTC, '
                         'and has none for that reason. DATE: QEMU\'s RTC there, which the '
                         'clock refuses as implausible, and no DHCP server until /now has '
                         'answered 503')
    return ap


def missing_texts(expected, console):
    """The texts of EXPECTED (--expect) that `console` does not hold."""
    return [text for text in expected if text not in console]


class Lab:
    """tap0 in a namespace of the test's own, with chronyd (when NTP) and, once started,
    dnsmasq on it. IPV6: tap0 has HOST_ADDR6 too, chronyd serves there, and dnsmasq sends
    RAs and answers DHCPv6. LEASE_DNS: whether the lease names dnsmasq as the DNS server."""

    def __init__(self, ipv6=False, lease_dns=True, ntp=True, address=HOST_ADDR + '/24'):
        netns.reexec_in_netns(mount=ntp)
        self.ipv6 = ipv6
        self.lease_dns = lease_dns
        self.dns = None
        self.peer = None
        self.earlier_log = ''
        netns.setup_tap('tap0', address)
        if ipv6:
            # nodad: the address is usable at once (no other node on the link can hold it).
            netns.sh('ip', '-6', 'addr', 'add', HOST_ADDR6 + '/64', 'dev', 'tap0', 'nodad')
        self.tmp = run_dir.make('hello')
        if ntp:
            ntp_peer.own_run_chrony()
            self.peer = ntp_peer.Chronyd(HOST_ADDR, '192.168.100.0/24',
                                         *((HOST_ADDR6, NET6) if ipv6 else ()))

    def dnsmasq_options(self, ipv6, ping=False):
        """DHCP and DNS on one address: pool.ntp.org is the host, and nothing is forwarded.
        PING: dnsmasq pings an address before it offers it in an IPv4 lab too."""
        # An option without a value is one dnsmasq does not send.
        options = ['--no-resolv', '--no-hosts', '--address=/pool.ntp.org/' + HOST_ADDR,
                   '--dhcp-option=option:dns-server' + (',' + HOST_ADDR if self.lease_dns
                                                        else ''), '--log-queries']
        if not ipv6:
            options += [] if ping else [NO_PING]
        else:
            # RAs for SLAAC with the Other flag, stateless DHCPv6 naming the host's DNS server
            # (RFC 4861, 4862, 8415 18.3.6), and pool.ntp.org's AAAA record.
            options += ['--enable-ra', '--dhcp-range=::,constructor:tap0,ra-stateless,64,10m',
                        '--dhcp-option=option6:dns-server,[%s]' % HOST_ADDR6,
                        '--address=/pool.ntp.org/' + HOST_ADDR6]
        return options

    def start_dnsmasq(self, ipv6=None, ping=False, lease=True):
        """Starts dnsmasq, in the place of the one running; IPV6=False leaves out RAs and
        DHCPv6 in a lab that has IPv6; PING keeps its ping of an address before it offers it
        in an IPv4 lab (the OFFER 3 s after the DISCOVER); LEASE=False: it ignores every
        client's DHCP (no host is known to it), so the image gets no IPv4 lease."""
        self.stop_dnsmasq()
        six = self.ipv6 if ipv6 is None else ipv6
        extra = self.dnsmasq_options(six, ping) + ([] if lease else ['--dhcp-ignore=tag:!known'])
        self.dns = netns.Dnsmasq('tap0', dns_port=53, extra=extra)

    def stop_dnsmasq(self):
        if self.dns:
            self.dns.stop()
            self.earlier_log += self.dns.read_log()
            self.dns = None

    def dnsmasq_log(self):
        """What every dnsmasq of this lab has logged so far."""
        return self.earlier_log + (self.dns.read_log() if self.dns else '')

    def wait_first_ra(self, within=FIRST_RA_S):
        """Waits until dnsmasq has sent an RA: whether one came WITHIN that many seconds."""
        deadline = time.monotonic() + within
        while not RA_LINE.search(self.dnsmasq_log()):
            if time.monotonic() > deadline:
                return False
            time.sleep(0.05)
        return True

    def console(self, keep=None):
        """The file for the guest's output: KEEP (--keep-console), or one in the lab's
        directory, which done() removes; a test killed at its time limit leaves it. Its
        path is printed first, for that case."""
        path = os.path.abspath(keep) if keep else os.path.join(self.tmp, 'console.log')
        print('hello_lab: the console is in %s' % path, flush=True)
        return qemu_run.output_file(path)

    def stop(self):
        """Stops the servers."""
        self.stop_dnsmasq()
        if self.peer:
            self.peer.stop()

    def done(self):
        """After a pass: the lab's directory goes, with the disk and the console in it."""
        shutil.rmtree(self.tmp, ignore_errors=True)


def cpu_model(arch, cpu=None):
    """CPU (--cpu), else the host's CPU under KVM and the fullest one elsewhere."""
    return cpu or ('host' if arch == 'x86_64' else 'max')


def boot_command(image, arch, tmp, display=None, cpu=None, rtc=None, monitor=False):
    """QEMU's command for IMAGE on tap0, its disk and variables copied into TMP. With
    DISPLAY (a device) or MONITOR, QEMU's monitor is the socket `monitor` in TMP. RTC: the
    date its RTC starts at."""
    vars_ = os.path.join(tmp, 'vars.fd')
    shutil.copy(qemu_run.vars_template(arch), vars_)
    img = os.path.join(tmp, 'esp.img')
    shutil.copy(image, img)
    cmd = qemu_run.qemu_command(
        img, vars_, netdev='tap,id=n0,ifname=tap0,script=no,downscript=no', mac=MAC, arch=arch,
        cpu=cpu_model(arch, cpu), devices=(display,) if display else ())
    if display or monitor:
        cmd += ['-monitor', 'unix:%s,server=on,wait=off' % os.path.join(tmp, 'monitor')]
    if rtc:
        cmd += ['-rtc', 'base=%s' % rtc]
    return cmd


def monitor(tmp, command):
    """Runs COMMAND on the monitor of the guest booted with TMP, or a RuntimeError."""
    try:
        qemu_run.monitor_command(os.path.join(tmp, 'monitor'), command)
    except OSError as e:
        raise RuntimeError('QEMU\'s monitor, %s: %s' % (command.split()[0], e)) from e


def output(out):
    """What the guest has written to OUT so far, read by position (os.pread) rather than
    through the file offset the guest shares (qemu_run.output_file): the guest's O_APPEND
    write between a seek(0) and a read moves that offset to the end, and the read gave ''.
    Line ends as text mode gave them: '\\r\\n' and a lone '\\r' are '\\n'."""
    fd = out.fileno()
    data = bytearray()
    while True:
        chunk = os.pread(fd, 1 << 16, len(data))
        if not chunk:
            break
        data += chunk
    text = data.decode('utf-8', errors='replace')
    return text.replace('\r\n', '\n').replace('\r', '\n')


def plain(out):
    """The console so far, its colours removed."""
    return SGR.sub('', output(out))


def wait_console(out, pattern, wait_s, guest=None):
    """The first match of PATTERN (text or compiled; ^ and $ are each line's in a text) on
    the plain console, or else on it undecorated (log_lines.py: an operation's end as the
    line it was before operations), waiting up to WAIT_S for it, or None; with GUEST, not
    past its end."""
    pattern = re.compile(pattern, re.MULTILINE) if isinstance(pattern, str) else pattern
    deadline = time.monotonic() + wait_s
    while True:
        over = time.monotonic() > deadline or (guest is not None and guest.poll() is not None)
        text = plain(out)
        found = pattern.search(text) or pattern.search(log_lines.undecorated(text))
        if found or over:
            return found
        time.sleep(0.1)


def wait_for(out, guest, pattern, deadline, what):
    """wait_console until DEADLINE (time.monotonic()), or a RuntimeError naming WHAT."""
    found = wait_console(out, pattern, deadline - time.monotonic(), guest)
    if not found:
        raise RuntimeError('no %s on the console' % what)
    return found
