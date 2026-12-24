"""A real NTP peer for hello-web's namespace tests (hello_linux_test.py, hello_qemu_test.py):
chronyd serving its local clock (`local stratum 8`) on one address of the namespace, and
the DNS answer that names it pool.ntp.org. chronyd runs with -x (it never sets the clock)
and keeps its files in /run/chrony, which the caller mounts as the namespace's own tmpfs
(netns.reexec_in_netns(mount=True); AppArmor lets chronyd write only there).
"""
import datetime
import json
import os
import socket
import subprocess
import time

CHRONYD = '/usr/sbin/chronyd'
CHRONYC = '/usr/bin/chronyc'
CONTROL = '/run/chrony/hello.sock'


def available():
    """Whether chronyd is installed (a test skips without it)."""
    return os.path.exists(CHRONYD)


def own_run_chrony():
    """Mounts a tmpfs on /run/chrony (in the namespace's own mounts)."""
    subprocess.run(['mount', '-t', 'tmpfs', '-o', 'mode=0700', 'tmpfs', '/run/chrony'],
                   check=True)


def serves(addr, port=123):
    """Whether an NTP server on ADDR answers a client's request as synchronized (RFC 5905
    7.3: a leap indicator of 3 says it is not)."""
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
        s.settimeout(0.2)
        try:
            s.connect((addr, port))
            s.send(b'\x23' + bytes(47))  # version 4, mode 3 (client)
            answer = s.recv(512)
        except OSError:  # nobody there yet
            return False
    return len(answer) >= 48 and answer[0] & 7 == 4 and answer[0] >> 6 != 3


class Chronyd:
    """chronyd serving NTP on `addr` port 123 to `allow`, and with `addr6` on that IPv6
    address too, to `allow6`, until stop(). With `also` (more IPv4 addresses of the
    namespace) it binds no IPv4 address, so it answers on each (chrony binds one IPv4
    address or all), and waits until each answers."""

    def __init__(self, addr, allow, addr6=None, allow6=None, also=()):
        six = ['bindaddress ' + addr6, 'allow ' + allow6] if addr6 else []
        bind = [] if also else ['bindaddress ' + addr]
        self.proc = subprocess.Popen(
            [CHRONYD, '-d', '-x', '-u', 'root', 'port 123'] + bind +
            ['allow ' + allow] + six + ['local stratum 8', 'cmdport 0',
                                        'bindcmdaddress ' + CONTROL,
                                        'pidfile /run/chrony/hello.pid'],
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        # `addr` is one of its clients too (the callers' ALLOW holds it).
        deadline = time.monotonic() + 10
        while not all(serves(a) for a in (addr,) + tuple(also)):
            if self.proc.poll() is not None:
                raise RuntimeError('chronyd failed to start (status %d)' % self.proc.returncode)
            if time.monotonic() > deadline:
                self.stop()
                raise RuntimeError('chronyd on %s gives no synchronized time after 10 s' % addr)
            time.sleep(0.01)

    def stop(self):
        if self.proc.poll() is None:
            try:
                self.proc.terminate()
            except PermissionError:
                # AppArmor may permit launching the daemon but deny signals from the
                # caller's profile. Administer only our namespace's private daemon.
                subprocess.run([CHRONYC, '-h', CONTROL, 'shutdown'], check=True,
                               capture_output=True, timeout=5)
            self.proc.wait(timeout=10)


# /now's members by quality (vtr/web/time_json.hpp): an RTC reading claims no stratum,
# offset or age; NTP's has all three.
NOW_MEMBERS = {
    'rtc': ['time', 'quality'],
    'synchronized': ['time', 'quality', 'stratum', 'offset_s', 'since_sync_s'],
    'past_holdover': ['time', 'quality', 'stratum', 'offset_s', 'since_sync_s'],
}


def now_reading(body):
    """/now's body ('{"time":"2026-12-15T10:20:30.123Z","quality":"synchronized",...}') as a
    dict, or None when it is not a reading with the members its quality has, in order."""
    try:
        reading = json.loads(body)
    except ValueError:
        return None
    if not isinstance(reading, dict) or list(reading) != NOW_MEMBERS.get(reading.get('quality')):
        return None
    return reading


def now_quality(body):
    """Where /now's body says its time comes from: "rtc", or "synchronized stratum N" or
    "past_holdover stratum N"; None when it is not a reading."""
    reading = now_reading(body)
    if reading is None:
        return None
    if 'stratum' in reading:
        return '%s stratum %d' % (reading['quality'], reading['stratum'])
    return reading['quality']


def time_problem(body, slack=2.0, source='synchronized stratum '):
    """Why /now's body is not the time now within `slack` seconds, its quality (now_quality)
    starting with `source`, or None. NTP's reading's offset is also within `slack`, and its
    age under a day (web::ntp's holdover): the offset is what the last adjustment left, so
    after NTP's first step too, however far that step moved the clock (decision 0108
    amendment A5)."""
    quality = now_quality(body)
    if quality is None or not quality.startswith(source):
        return '/now %r is not a time from %r' % (body, source)
    reading = now_reading(body)
    try:
        got = datetime.datetime.strptime(reading['time'], '%Y-%m-%dT%H:%M:%S.%fZ').replace(
            tzinfo=datetime.timezone.utc)
    except (TypeError, ValueError):
        return '/now %r is not a UTC time' % body
    off = abs((got - datetime.datetime.now(datetime.timezone.utc)).total_seconds())
    if off > slack:
        return '/now %r is %.3f s from now' % (reading['time'], off)
    if 'offset_s' in reading and not (abs(reading['offset_s']) <= slack and
                                      0 <= reading['since_sync_s'] < 86400):
        return '/now %r: an offset or age out of range' % body
    return None
