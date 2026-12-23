"""tools/interop/interop_runner.py: the runner's result JSON read into one case's verdict,
the verdict judged against the findings, and the pinned images checked by digest. The
fixture's shape is the runner's own output (interop.py's _export_results, commit 1458e18),
trimmed to one pair."""
import contextlib
import importlib.util
import io
import json
from pathlib import Path
import re
import unittest

ROOT = Path(__file__).resolve().parents[2]
SPEC = importlib.util.spec_from_file_location('interop_runner_driver',
                                              ROOT / 'tools/interop/interop_runner.py')
runner = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(runner)


def output(*results):
    """The runner's result JSON for one (client, server) pair with `results` as
    (name, verdict)."""
    return json.dumps({
        'servers': ['vtr'], 'clients': ['quic-go'], 'start_time': 0, 'end_time': 1,
        'log_dir': 'logs', 'urls': {}, 'tests': {}, 'quic_draft': 1, 'quic_version': '0x1',
        'results': [[{'abbr': n[:2].upper(), 'name': n, 'result': v} for n, v in results]],
        'measurements': [[]]})


class VerdictTest(unittest.TestCase):
    def test_reads_each_verdict(self):
        for verdict in ('succeeded', 'failed', 'unsupported'):
            self.assertEqual(runner.verdict_of(output(('handshake', verdict)), 'handshake'),
                             verdict)

    def test_reads_the_named_case_among_others(self):
        text = output(('transfer', 'failed'), ('handshake', 'succeeded'))
        self.assertEqual(runner.verdict_of(text, 'handshake'), 'succeeded')
        self.assertEqual(runner.verdict_of(text, 'transfer'), 'failed')

    def test_refuses_a_missing_case(self):
        with self.assertRaises(ValueError):
            runner.verdict_of(output(('transfer', 'succeeded')), 'handshake')

    def test_refuses_an_unknown_or_absent_verdict(self):
        # The runner writes None for a case it never ran (a compliance refusal).
        for verdict in (None, 'passed', ''):
            with self.assertRaises(ValueError):
                runner.verdict_of(output(('handshake', verdict)), 'handshake')

    def test_refuses_other_than_one_pair(self):
        two = json.loads(output(('handshake', 'succeeded')))
        two['results'].append(two['results'][0])
        with self.assertRaises(ValueError):
            runner.verdict_of(json.dumps(two), 'handshake')
        none = json.loads(output(('handshake', 'succeeded')))
        none['results'] = []
        with self.assertRaises(ValueError):
            runner.verdict_of(json.dumps(none), 'handshake')


class JudgeTest(unittest.TestCase):
    FINDINGS = {('ecn', 'quic-go'): ('failed', 'no ECN marks (RFC 9000 13.4)'),
                ('v2', 'ngtcp2'): ('unsupported', 'no QUIC v2 (RFC 9369)')}

    def test_success_without_finding_passes(self):
        self.assertIsNone(runner.judge('handshake', 'quic-go', 'succeeded', self.FINDINGS))

    def test_failure_without_finding_fails(self):
        for verdict in ('failed', 'unsupported'):
            why = runner.judge('handshake', 'quic-go', verdict, self.FINDINGS)
            self.assertIn('handshake against quic-go: %s' % verdict, why)

    def test_listed_finding_passes(self):
        self.assertIsNone(runner.judge('ecn', 'quic-go', 'failed', self.FINDINGS))
        self.assertIsNone(runner.judge('v2', 'ngtcp2', 'unsupported', self.FINDINGS))

    def test_finding_is_per_peer(self):
        self.assertIsNotNone(runner.judge('ecn', 'ngtcp2', 'failed', self.FINDINGS))

    def test_finding_with_another_verdict_fails(self):
        self.assertIsNotNone(runner.judge('ecn', 'quic-go', 'unsupported', self.FINDINGS))

    def test_finding_that_succeeds_is_reported(self):
        why = runner.judge('ecn', 'quic-go', 'succeeded', self.FINDINGS)
        self.assertIn('now succeeds', why)

    def test_findings_name_known_cases_and_peers(self):
        for (case, peer), (verdict, why) in runner.FINDINGS.items():
            self.assertIn(case, runner.CASES)
            self.assertIn(peer, runner.PEERS)
            self.assertIn(verdict, ('failed', 'unsupported'))
            self.assertTrue(why)


class ImagesTest(unittest.TestCase):
    def present(self):
        return {p.split('@')[0] + ':latest': ['other@sha256:00', p]
                for p in runner.IMAGES.values()}

    def test_all_pinned(self):
        images = self.present()
        self.assertIsNone(runner.pinned_images(images.get))

    def test_one_absent(self):
        for name in self.present():
            images = self.present()
            del images[name]
            self.assertTrue(runner.pinned_images(images.get).startswith('absent: ' + name))

    def test_one_with_another_digest(self):
        for name in self.present():
            images = self.present()
            images[name] = ['%s@sha256:%s' % (name.split(':')[0], '1' * 64)]
            self.assertTrue(runner.pinned_images(images.get).startswith('wrong: ' + name))

    def test_pins_match_the_fetch_script(self):
        fetch = (ROOT / 'tools/interop/fetch-interop-runner.sh').read_text()
        for pinned in runner.IMAGES.values():
            self.assertIn(pinned, fetch)


class EndpointTest(unittest.TestCase):
    def test_cases_match_run_endpoint(self):
        script = (ROOT / 'tools/interop/qns/run_endpoint.sh').read_text()
        served = set()
        for line in script.splitlines():
            found = re.match(r'\s*([a-z0-9-]+(?: \| [a-z0-9-]+)*)\)', line)
            if found:
                served.update(found.group(1).split(' | '))
        self.assertTrue(served, 'no case list in run_endpoint.sh')
        for name in served:
            self.assertIn(name, set(runner.CASES) | {'multiconnect'}, name)

    def test_usage_refuses_unknown_case_or_peer(self):
        with contextlib.redirect_stderr(io.StringIO()) as err:
            self.assertEqual(runner.main(['x', 'nonesuch', 'quic-go', '/bin/true']), 2)
            self.assertEqual(runner.main(['x', 'handshake', 'nonesuch', '/bin/true']), 2)
            self.assertEqual(runner.main(['x', 'handshake', 'quic-go']), 2)
            # http3 is hello_web_qns's: without it the case is refused, not run on quic_hq.
            self.assertEqual(runner.main(['x', 'http3', 'quic-go', '/bin/true']), 2)
        self.assertIn('usage: interop_runner.py CASE PEER QUIC_HQ', err.getvalue())


if __name__ == '__main__':
    unittest.main()
