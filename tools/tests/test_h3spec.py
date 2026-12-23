"""tools/interop/h3spec.py: h3spec 0.1.15's output read into pass, fail and skip, the
verdict judged against the findings, and the pinned binary's digest. The fixture's lines
are h3spec's own, from a run against quic_hq (trimmed)."""
import hashlib
import importlib.util
import os
from pathlib import Path
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
SPEC = importlib.util.spec_from_file_location('h3spec_driver',
                                              ROOT / 'tools/interop/h3spec.py')
h3spec = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(h3spec)

KEY_UPDATE = ('MUST send unexpected_message TLS alert if KeyUpdate in Handshake is received '
              '[TLS 6]')
ZERO_RTT = 'MUST send PROTOCOL_VIOLATION if CRYPTO in 0-RTT is received [TLS 8.3]'
FLOW = ('MUST send FLOW_CONTROL_ERROR if a STREAM frame with a large offset is received '
        '[Transport 4.1]')
LIMIT = 'MUST send STREAM_LIMIT_ERROR if a stream ID exceeds the limit [Transport 4.6]'
DATA = 'MUST send H3_FRAME_UNEXPECTED if DATA is received before HEADERS [HTTP/3 4.1]'

OUTPUT = '''
QUIC servers
  %s [\u2714]
  %s [\u2714]
  %s [\u2718]
  %s [\u2010]
    # PENDING: 0-RTT is not possible. Use "h3spec -s 0-RTT" next time.
HTTP/3 servers
  %s [\u2010]
    # PENDING: hq-interop is negotiated. Use "h3spec -s HTTP/3" next time.

Failures:

  TransportError.hs:231:32: 
  1) QUIC servers %s
       predicate failed on expected exception: QUICException
       TransportErrorIsReceived ProtocolViolation ""

  To rerun use: --match "/QUIC servers/%s/" --seed 1122112131

Randomized with seed 1122112131

Finished in 2.3733 seconds
5 examples, 1 failure, 2 pending
''' % (FLOW, LIMIT, KEY_UPDATE, ZERO_RTT, DATA, KEY_UPDATE, KEY_UPDATE)

Q = 'QUIC servers'


class Parse(unittest.TestCase):
    def test_each_mark_is_its_verdict_in_its_group(self):
        r = h3spec.parse(OUTPUT)
        self.assertTrue(r == {(Q, FLOW): 'pass', (Q, LIMIT): 'pass', (Q, KEY_UPDATE): 'fail',
                              (Q, ZERO_RTT): 'skip', ('HTTP/3 servers', DATA): 'skip'}, r)

    def test_a_missing_summary_is_refused(self):
        with self.assertRaisesRegex(ValueError, 'no summary'):
            h3spec.parse(OUTPUT.replace('5 examples, 1 failure, 2 pending', ''))

    def test_a_summary_that_disagrees_is_refused(self):
        for summary in ('6 examples, 1 failure, 2 pending', '5 examples, 2 failures, 2 pending',
                        '5 examples, 1 failure, 1 pending'):
            with self.subTest(summary=summary), self.assertRaisesRegex(ValueError, 'summary'):
                h3spec.parse(OUTPUT.replace('5 examples, 1 failure, 2 pending', summary))

    def test_a_summary_without_pending_counts_none(self):
        text = ('\nQUIC servers\n  %s [\u2714]\n\nFinished in 1 seconds\n'
                '1 example, 0 failures\n' % FLOW)
        self.assertTrue(h3spec.parse(text) == {(Q, FLOW): 'pass'})

    def test_a_case_before_a_group_is_refused(self):
        with self.assertRaisesRegex(ValueError, 'before any group'):
            h3spec.parse('  %s [\u2714]\n1 example, 0 failures\n' % FLOW)


class Judge(unittest.TestCase):
    def test_a_finding_that_fails_and_a_known_skip_pass(self):
        r = h3spec.parse(OUTPUT)
        del r[('HTTP/3 servers', DATA)]
        self.assertEqual(h3spec.judge(r, {KEY_UPDATE: 'why'}, {ZERO_RTT: 'why'}), [])

    def test_a_failure_not_listed_is_a_problem(self):
        r = {(Q, FLOW): 'pass', (Q, LIMIT): 'fail'}
        self.assertEqual(h3spec.judge(r, {}, {}), ['failed: QUIC servers / ' + LIMIT])

    def test_a_finding_that_passes_is_a_problem(self):
        r = {(Q, FLOW): 'pass', (Q, KEY_UPDATE): 'pass'}
        problems = h3spec.judge(r, {KEY_UPDATE: 'why'}, {})
        self.assertEqual(len(problems), 1)
        self.assertIn('passes now', problems[0])
        self.assertIn(KEY_UPDATE, problems[0])

    def test_a_pending_case_not_listed_is_a_problem(self):
        r = {(Q, FLOW): 'pass', (Q, ZERO_RTT): 'skip'}
        self.assertEqual(h3spec.judge(r, {}, {}), ['pending: QUIC servers / ' + ZERO_RTT])

    def test_a_run_with_no_pass_is_a_problem(self):
        self.assertEqual(h3spec.judge({(Q, ZERO_RTT): 'skip'}, {}, {ZERO_RTT: 'why'}),
                         ['no case passed'])
        self.assertEqual(h3spec.judge({}, {}, {}), ['no case passed'])

    def test_the_lists_are_the_real_case_names(self):
        self.assertIn('treats a repeated setting identifier as an error whatever its value '
                      '[HTTP/3 7.2.4]', h3spec.FINDINGS)
        self.assertNotIn(KEY_UPDATE, h3spec.FINDINGS)  # RFC 9001 6: 0x010a, now passes
        self.assertIn(ZERO_RTT, h3spec.SKIPS)


class Pin(unittest.TestCase):
    def test_absent_is_none_wrong_digest_exits_and_the_pin_is_returned(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = os.path.join(tmp, 'h3spec')
            self.assertIsNone(h3spec.pinned_binary({'VTR_H3SPEC': path}))
            with open(path, 'wb') as f:
                f.write(b'not h3spec')
            with self.assertRaises(SystemExit) as e:
                h3spec.pinned_binary({'VTR_H3SPEC': path})
            self.assertEqual(e.exception.code, 1)
            saved = h3spec.SHA256
            try:
                h3spec.SHA256 = hashlib.sha256(b'not h3spec').hexdigest()
                self.assertEqual(h3spec.pinned_binary({'VTR_H3SPEC': path}), path)
            finally:
                h3spec.SHA256 = saved


if __name__ == '__main__':
    unittest.main()
