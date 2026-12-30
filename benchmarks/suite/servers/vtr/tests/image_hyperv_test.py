#!/usr/bin/env python3
"""The image for Hyper-V in QEMU, with the words that the suite writes into it: it reads them,
joins the host's bus, and says why it ends. QEMU's bus has no time to give, so it always ends.

Usage: image_hyperv_test.py shop_hyperv.img
"""
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.join(HERE, '../../../../..')
sys.path[:0] = [os.path.join(HERE, '..'), os.path.join(ROOT, 'tools/netns')]
import image  # noqa: E402
import run_dir  # noqa: E402

WORDS = ['--listen', '0.0.0.0:80', '--end-at', '0.0.0.0:9000', '--postgres', '192.0.2.1:25432',
         '--memcached', '192.0.2.1:21211']


def main():
    path = os.path.join(run_dir.make('shop-hyperv'), 'shop.img')
    with open(sys.argv[1], 'rb') as f:
        with_words = image.written_into(f.read(), WORDS)
    with open(path, 'wb') as f:
        f.write(with_words)
    return subprocess.run([
        sys.executable, os.path.join(ROOT, 'tools/test-runner/qemu_run.py'), '--image', path,
        # As a disk of a virtual machine of the second generation.
        '--vhdx', '--cpu', 'host,hv-vpindex,hv-time,hv-synic,hv-stimer',
        '--device', 'vmbus-bridge', '--timeout', '50', '--expect-status', '35',
        '--expect', 'no network: the host offers no network adapter',
        '--expect', 'shop: the host offers no time', '--expect', 'shop: ended'],
        check=False).returncode


if __name__ == '__main__':
    sys.exit(main())
