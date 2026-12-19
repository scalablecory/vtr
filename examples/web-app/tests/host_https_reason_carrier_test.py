"""Real handshake failure paths, retained through M1's actual failure-output function."""
import os
import re
import subprocess
import sys

peer = subprocess.run([sys.argv[1]], capture_output=True, text=True, timeout=20)
assert peer.returncode == 0, peer.stdout + peer.stderr
carrier = subprocess.run(
    [sys.executable, '-c',
     'import sys; sys.path.insert(0, sys.argv[1]); import m1_test; '
     'm1_test.fail("forced handshake failure", [("app", sys.stdin.read())])',
     os.path.dirname(os.path.abspath(__file__))],
    input=peer.stderr, capture_output=True, text=True, timeout=5)
assert carrier.returncode != 0
assert carrier.stdout == ''
assert '--- app ---' in carrier.stderr
assert 'M1 FAILED: forced handshake failure' in carrier.stderr
for label, code, stopping, has_alert, alert, from_peer in [
        ('eof', 'connection reset', 0, 0, 0, 0), ('io', 'I/O failure', 0, 0, 0, 0),
        ('deadline', 'canceled', 0, 0, 0, 0), ('stopping', 'canceled', 1, 0, 0, 0),
        ('stopping-io', 'I/O failure', 1, 0, 0, 0),
        ('peer-alert', 'protocol violation', 0, 1, 50, 1),
        ('local-alert', 'protocol violation', 0, 1, 10, 0)]:
    text = carrier.stderr.split('fixture %s begin\n' % label, 1)[1].split(
        'fixture %s end\n' % label, 1)[0]
    reason = 'code=%s stopping=%d has_alert=%d alert=%d peer=%d' % (
        code, stopping, has_alert, alert, from_peer)
    assert reason in text, text
    assert text.index(reason) < text.index('fixture transport closed'), text
text = carrier.stderr.split('fixture bound begin\n', 1)[1].split('fixture bound end\n', 1)[0]
reasons = re.findall(r'^https handshake error (\d+): .*$', text, re.M)
assert reasons == [str(i) for i in range(1, 9)], reasons
assert len(text) < 2000, len(text)
assert text.count('fixture transport closed\n') == 10
print('host HTTPS reasons: throw/false paths retained before cleanup; eight-line bound')
