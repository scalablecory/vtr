"""Successful existing M1 clients must not produce a server handshake-error report."""
import os
import re
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import m1_test as m1  # noqa: E402

m1.netns.reexec_in_netns()
m1.netns.setup_dummy('eth0', m1.HOST_ADDR + '/24')
with tempfile.TemporaryDirectory(prefix='vtr-host-reason-success-') as directory:
    ca, chain, key = m1.make_credentials(directory)
    with m1.qemu_run.output_file() as output:
        proc = subprocess.Popen(
            [sys.argv[1], '--interface', 'eth0', '--port', '80', '--hostname', m1.NAME,
             '--tls-chain', chain, '--tls-key', key], stdout=output, stderr=subprocess.STDOUT)
        try:
            assert m1.wait_output(output, 'ready %s port 80' % m1.HOST_ADDR, time.time() + 10)
            # The original helper retains all sixteen response and TLS/certificate checks.
            m1.check_https_clients(m1.HOST_ADDR, ca)
            proc.terminate()
            assert proc.wait(timeout=10) == 0
        finally:
            if proc.poll() is None:
                proc.kill()
            proc.wait(timeout=5)
            output.seek(0)
            text = output.read()
            sys.stderr.write(text)
    assert 'https handshake error' not in text, text
    for name, expected in [('handshakes', 8), ('handshake_failures', 0), ('slots_in_use', 0)]:
        found = re.search(r'^https\.%s (\d+)(?: gauge)?$' % name, text, re.M)
        assert found and int(found.group(1)) == expected, (name, text)
print('host HTTPS reasons: eight verified successful TLS clients, no error reports')
