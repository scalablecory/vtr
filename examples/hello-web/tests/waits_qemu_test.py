#!/usr/bin/env python3
"""hello_web_waits (tests/waits_app.cpp) as a UEFI image under QEMU (ctest
hello_web_waits_qemu): waits_client.py's checks against the image at its leased address, its
pools run out by real connections over the native stack, recovering and not.

usage: waits_qemu_test.py IMAGE CA|--plain --arch x86_64|aarch64   (--plain: the image
without HTTPS, and no wait run to its deadline)
"""
import os
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import hello_qemu_test as hello  # noqa: E402  (it puts tools/netns and the runner on the path)
from link_local_qemu_test import plain, wait_for  # noqa: E402
import netns  # noqa: E402
import qemu_run  # noqa: E402
import waits_client  # noqa: E402


def main():
    image, ca = sys.argv[1], None if sys.argv[2] == '--plain' else sys.argv[2]
    arch = sys.argv[sys.argv.index('--arch') + 1]
    netns.reexec_in_netns()
    netns.setup_tap('tap0', hello.HOST_ADDR + '/24')
    started = time.monotonic()
    with tempfile.TemporaryDirectory(prefix='vtr-waits-qemu-') as tmp:
        out = qemu_run.output_file()
        dns = netns.Dnsmasq('tap0')
        guest = subprocess.Popen(hello.boot_command(image, arch, tmp), stdout=out,
                                 stderr=subprocess.STDOUT)
        try:
            leased = wait_for(out, guest, r'^address (192\.168\.100\.\d+) at ', started + 45,
                              'lease')
            wait_for(out, guest, r'ready: serving HTTP on http://', started + 50, 'HTTP listener')
            waits_client.exercise(waits_client.Host(leased.group(1), 80, 443, ca))
            if guest.poll() is not None:
                raise RuntimeError('the image stopped')
        except Exception:
            print(plain(out)[-5000:])
            raise
        finally:
            guest.kill()
            guest.wait()
            dns.stop()
            out.close()
    print('waits_qemu ok: %s, %.1f s' % (arch, time.monotonic() - started))


if __name__ == '__main__':
    main()
