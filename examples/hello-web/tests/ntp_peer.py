"""A real NTP peer for hello-web's namespace tests (hello_linux_test.py, hello_qemu_test.py):
chronyd serving its local clock (`local stratum 8`) on one address of the namespace, and
the DNS answer that names it pool.ntp.org. chronyd runs with -x (it never sets the clock)
and keeps its files in /run/chrony, which the caller mounts as the namespace's own tmpfs
(netns.reexec_in_netns(mount=True); AppArmor lets chronyd write only there).
"""
import datetime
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


def time_problem(body, slack=2.0):
    """Why /now's body ("2026-12-15T10:20:30.123Z\\n") is not the time now within `slack`
    seconds, or None."""
    text = body.strip()
    try:
        got = datetime.datetime.strptime(text, '%Y-%m-%dT%H:%M:%S.%fZ').replace(
            tzinfo=datetime.timezone.utc)
    except ValueError:
        return '/now %r is not a UTC time' % body
    off = abs((got - datetime.datetime.now(datetime.timezone.utc)).total_seconds())
    if off > slack:
        return '/now %r is %.3f s from now' % (text, off)
    return None
