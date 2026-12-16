"""A real NTP peer for hello-web's namespace tests (hello_linux_test.py, hello_qemu_test.py):
chronyd serving its local clock (`local stratum 8`) on one address of the namespace, and
the DNS answer that names it pool.ntp.org. chronyd runs with -x (it never sets the clock)
and keeps its files in /run/chrony, which the caller mounts as the namespace's own tmpfs
(netns.reexec_in_netns(mount=True); AppArmor lets chronyd write only there).
"""
import datetime
import json
import os
import subprocess
import time

CHRONYD = '/usr/sbin/chronyd'


def available():
    """Whether chronyd is installed (a test skips without it)."""
    return os.path.exists(CHRONYD)


def own_run_chrony():
    """Mounts a tmpfs on /run/chrony (in the namespace's own mounts)."""
    subprocess.run(['mount', '-t', 'tmpfs', 'tmpfs', '/run/chrony'], check=True)


class Chronyd:
    """chronyd serving NTP on `addr` port 123 to `allow`, and with `addr6` on that IPv6
    address too, to `allow6`, until stop()."""

    def __init__(self, addr, allow, addr6=None, allow6=None):
        six = ['bindaddress ' + addr6, 'allow ' + allow6] if addr6 else []
        self.proc = subprocess.Popen(
            [CHRONYD, '-d', '-x', '-u', 'root', 'port 123', 'bindaddress ' + addr,
             'allow ' + allow] + six + ['local stratum 8', 'cmdport 0',
                                        'pidfile /run/chrony/hello.pid'],
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        time.sleep(1.0)  # chronyd selects its local reference before it answers
        if self.proc.poll() is not None:
            raise RuntimeError('chronyd failed to start (status %d)' % self.proc.returncode)

    def stop(self):
        if self.proc.poll() is None:
            self.proc.terminate()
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


def time_problem(body, slack=2.0, source='synchronized stratum ', max_offset_s=None):
    """Why /now's body is not the time now within `slack` seconds, its quality (now_quality)
    starting with `source`, or None. NTP's reading's offset (the last adjustment's) is also
    within `max_offset_s` (default `slack`), and its age under a day (web::ntp's holdover).
    The latest adjustment may be NTP's first step, whose offset is how far the clock was
    off before it: a host's RTC seed's error, or on a host with no seed the whole distance
    from the raw clock's epoch; the caller bounds it accordingly."""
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
    max_offset = slack if max_offset_s is None else max_offset_s
    if 'offset_s' in reading and not (abs(reading['offset_s']) <= max_offset and
                                      0 <= reading['since_sync_s'] < 86400):
        return '/now %r: an offset or age out of range' % body
    return None
