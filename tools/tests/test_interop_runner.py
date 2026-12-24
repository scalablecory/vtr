"""tools/interop/interop_runner.py: the runner's result JSON read into one case's verdict,
the verdict judged against the findings, and the pinned images checked by digest. The
fixture's shape is the runner's own output (interop.py's _export_results, commit 1458e18),
trimmed to one pair."""
import contextlib
import importlib.util
import io
import json
import os
from pathlib import Path
import re
import subprocess
import tempfile
import unittest
from unittest import mock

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


class CaseListTest(unittest.TestCase):
    def test_reads_the_cases_in_order_with_their_tests(self):
        got = runner.read_cases('# case not-one quic\ncase b quic\ncase a none\n'
                                'case h hello-web\nendpoint b quic_hq --retry\n')
        self.assertEqual(list(got.items()), [('b', 'quic'), ('a', 'none'), ('h', 'hello-web')])

    def test_refuses_a_malformed_or_repeated_case(self):
        for text in ('case a\n', 'case a quic more\n', 'case a other\n', 'case  a quic\n',
                     'cases a quic\n', 'case a quic\ncase a none\n'):
            with self.subTest(text=text), self.assertRaises(ValueError):
                runner.read_cases(text)

    def test_http3_alone_needs_hello_web_qns(self):
        self.assertEqual(runner.NEEDS_HELLO_WEB_QNS, ('http3',))

    def test_every_line_of_the_list_is_one_its_readers_know(self):
        # CMake and the shell skip a line they do not know: a misspelt one would vanish.
        for line in (ROOT / 'tools/interop/qns/runner_cases.txt').read_text().splitlines():
            self.assertRegex(line, r'^(#.*|case [a-z0-9-]+ (quic|hello-web|none)|'
                                   r'endpoint [a-z0-9-]+ (quic_hq|hello_web_qns)( --[a-z]+)*)$')

    def test_cmake_registers_the_quic_cases_of_the_list(self):
        # The component's own lines, run by CMake as a script with add_test recorded.
        cmake = (ROOT / 'libraries/net/quic/CMakeLists.txt').read_text()
        block = re.search(r'^ *set\(quic_runner_list .*?^( *)foreach\(peer.*?^\1endforeach\(\)$',
                          cmake, re.S | re.M).group(0)
        block = re.sub(r'^ *set_property\(DIRECTORY.*$', '', block, flags=re.M)
        block = block.replace('$<TARGET_FILE:quic_hq>', 'quic_hq')
        with tempfile.TemporaryDirectory() as tmp:
            script = Path(tmp) / 'cases.cmake'
            script.write_text('set(VTR_ROOT "%s")\n'
                              'function(add_test)\n  message("${ARGV}")\nendfunction()\n'
                              'function(set_tests_properties)\nendfunction()\n%s\n'
                              % (ROOT, block))
            run = subprocess.run(['cmake', '-P', str(script)], capture_output=True, text=True,
                                 check=True)
        got = re.findall(r'NAME;(.*?);COMMAND;.*interop_runner\.py;(.*?);(.*?);', run.stderr)
        want = [(('quic_runner_%s_%s' % (p, c)).replace('-', '_'), c, p)
                for p in runner.PEERS for c, tests in runner.CASES.items() if tests == 'quic']
        self.assertEqual(got, want)
        self.assertEqual(run.stderr.count('NAME;'), len(want))  # none the pattern passes over


class EndpointTest(unittest.TestCase):
    """run_endpoint.sh, its paths moved into a directory of the test's, with servers that
    print how they were started."""

    @classmethod
    def setUpClass(cls):
        tmp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(tmp.cleanup)
        cls.dir = Path(tmp.name)
        (cls.dir / 'bin').mkdir()
        (cls.dir / 'certs').mkdir()
        for name in ('quic_hq', 'hello_web_qns'):
            server = cls.dir / 'bin' / name
            server.write_text('#!/bin/sh\necho "%s $*"\n' % name)
            server.chmod(0o755)
        subprocess.run(['openssl', 'req', '-x509', '-newkey', 'ec', '-pkeyopt',
                        'ec_paramgen_curve:P-256', '-nodes', '-subj', '/CN=server', '-keyout',
                        str(cls.dir / 'certs/priv.key'), '-out', str(cls.dir / 'certs/cert.pem')],
                       check=True, capture_output=True)
        text = (ROOT / 'tools/interop/qns/run_endpoint.sh').read_text()
        for old, new in (('/setup.sh', 'true'), ('/usr/local/bin/', str(cls.dir / 'bin') + '/'),
                         ('/certs/', str(cls.dir / 'certs') + '/'),
                         ('/runner_cases.txt', str(cls.dir / 'cases.txt'))):
            assert old in text, old
            text = text.replace(old, new)
        cls.script = cls.dir / 'run_endpoint.sh'
        cls.script.write_text(text)

    def start(self, case, role='server', cases=None):
        """(exit status, the server's command line)."""
        listed = ROOT / 'tools/interop/qns/runner_cases.txt'
        (self.dir / 'cases.txt').write_text(listed.read_text() if cases is None else cases)
        run = subprocess.run(['bash', str(self.script)], capture_output=True, text=True,
                             check=False, env=dict(os.environ, ROLE=role, TESTCASE=case,
                                                   TMPDIR=str(self.dir)))
        return run.returncode, run.stdout.strip()

    def test_each_listed_case_starts_its_server_with_its_options(self):
        for case, server, last in (('handshake', 'quic_hq serve', '--trace'),
                                   ('transfer', 'quic_hq serve', '--trace'),
                                   ('chacha20', 'quic_hq serve', '--trace'),
                                   ('multiconnect', 'quic_hq serve', '--trace'),
                                   ('keyupdate', 'quic_hq serve', '--trace'),
                                   ('ecn', 'quic_hq serve', '--trace'),
                                   ('resumption', 'quic_hq serve', '--trace'),
                                   ('retry', 'quic_hq serve', '--trace --retry'),
                                   ('http3', 'hello_web_qns --tls-chain', '--connections 32')):
            with self.subTest(case=case):
                status, line = self.start(case)
                self.assertEqual(status, 0)
                self.assertTrue(line.startswith(server) and line.endswith(' ' + last), line)

    def test_a_case_not_listed_and_the_client_role_are_unsupported(self):
        for case, role in (('zerortt', 'server'), ('v2', 'server'), ('longrtt', 'server'),
                           ('', 'server'), ('handshake', 'client')):
            with self.subTest(case=case, role=role):
                self.assertEqual(self.start(case, role), (127, ''))

    def test_the_list_decides_not_the_script(self):
        listed = 'case added none\nendpoint added quic_hq --slow --more\n'
        status, line = self.start('added', cases=listed)
        self.assertEqual(status, 0)
        self.assertTrue(line.endswith(' --trace --slow --more'), line)
        self.assertEqual(self.start('handshake', cases=listed), (127, ''))
        self.assertEqual(self.start('added', cases='case added quic\n'), (127, ''))

    def test_the_image_is_built_with_every_file_it_copies(self):
        copied = re.search(r'^COPY (run_endpoint.*) /$',
                           (ROOT / 'tools/interop/qns/Dockerfile').read_text(), re.M)
        self.assertEqual({'Dockerfile', *copied.group(1).split()}, set(runner.IMAGE_FILES))


class LeftoversTest(unittest.TestCase):
    OLD = 'quic-interop-runner-1458e18'

    def test_names_what_an_old_run_left(self):
        there = {'ps': [('client', ''), ('odd', self.OLD), ('db', 'shop')],
                 'network': [('bridge', ''), (self.OLD + '_leftnet', self.OLD)]}
        self.assertEqual(runner.leftovers(there.get),
                         ['container client', 'container odd',
                          'network %s_leftnet' % self.OLD])

    def test_others_are_not_in_the_way(self):
        there = {'ps': [('shop-server-1', 'shop')], 'network': [('bridge', ''), ('sim', 'x')]}
        self.assertEqual(runner.leftovers(there.get), [])

    def test_reads_dockers_listing_and_reports_its_failure(self):
        with tempfile.TemporaryDirectory() as tmp:
            docker = Path(tmp) / 'docker'
            path = tmp + os.pathsep + os.environ['PATH']
            docker.write_text('#!/bin/sh\necho "$1 $2" >> %s/calls\nprintf "sim\\tp1\\nx\\t\\n"\n'
                              % tmp)
            docker.chmod(0o755)
            with mock.patch.dict(os.environ, PATH=path):
                self.assertEqual(runner.docker_names('ps'), [('sim', 'p1'), ('x', '')])
                self.assertEqual(runner.docker_names('network'), [('sim', 'p1'), ('x', '')])
                self.assertEqual((Path(tmp) / 'calls').read_text(), 'ps -a\nnetwork ls\n')
                docker.write_text('#!/bin/sh\necho no daemon >&2\nexit 1\n')
                with self.assertRaisesRegex(RuntimeError, 'no daemon'):
                    runner.docker_names('ps')


class SweepTest(unittest.TestCase):
    def sweep(self, outcome, with_qns=True):
        """(status, the runs made, the report), each run taking two seconds of a clock."""
        now, runs = [100.0], []

        def run_one(case, peer):
            runs.append((case, peer))
            now[0] += 2
            return outcome(case, peer)
        with contextlib.redirect_stdout(io.StringIO()) as out:
            status = runner.sweep(run_one, with_qns, clock=lambda: now[0])
        return status, runs, out.getvalue()

    def test_runs_every_case_against_every_peer_and_prints_its_seconds(self):
        status, runs, text = self.sweep(lambda c, p: (0, 'succeeded'))
        self.assertEqual(status, 0)
        self.assertEqual(runs, [(c, p) for c in runner.CASES for p in runner.PEERS])
        for case, peer in runs:
            self.assertRegex(text, r'(?m)^  %s +%s +succeeded +2\.0 s' % (case, peer))
        self.assertIn('sweep: %d runs, 0 failed, %.1f s in all\n' % (len(runs), 2 * len(runs)),
                      text)

    def test_one_failure_fails_the_sweep_after_every_case_ran(self):
        status, runs, text = self.sweep(
            lambda c, p: (1, 'failed') if (c, p) == ('handshake', 'ngtcp2') else (0, 'ok'))
        self.assertEqual((status, len(runs)), (1, len(runner.CASES) * len(runner.PEERS)))
        self.assertIn(', 1 failed, ', text)

    def test_a_case_without_a_ctest_fails_nothing(self):
        status, _, text = self.sweep(
            lambda c, p: (1, 'over time') if runner.CASES[c] == 'none' else (0, 'succeeded'))
        self.assertEqual(status, 0)
        self.assertRegex(text, r'(?m)^  handshakeloss +ngtcp2 +over time +2\.0 s  \(no ctest\)$')

    def test_without_hello_web_qns_its_cases_are_named_as_not_run(self):
        _, runs, text = self.sweep(lambda c, p: (0, 'succeeded'), with_qns=False)
        self.assertNotIn('http3', [c for c, _ in runs])
        self.assertIn('not run: http3 ', text)

    def main(self, argv, left):
        """main with the runner, Docker and the images present and `left` the leftovers:
        (status, sweeps started, output)."""
        with tempfile.TemporaryDirectory() as tmp, \
                contextlib.redirect_stdout(io.StringIO()) as out:
            (Path(tmp) / 'interop.py').touch()
            with mock.patch.multiple(
                    runner, RUNNER=tmp, pinned_images=mock.Mock(return_value=None),
                    leftovers=mock.Mock(**left), build_image=mock.Mock(return_value='i'),
                    sweep=mock.Mock(return_value=0), run_case=mock.Mock(return_value=(0, 'x'))), \
                    mock.patch.object(runner.subprocess, 'run',
                                      return_value=mock.Mock(returncode=0)):
                status = runner.main(argv)
                return status, runner.sweep.call_count, out.getvalue()

    def test_refuses_to_start_beside_an_old_run(self):
        argv = ['x', '--sweep', '/q']
        self.assertEqual(self.main(argv, {'return_value': []})[:2], (0, 1))
        status, sweeps, text = self.main(argv, {'return_value': ['container sim']})
        self.assertEqual((status, sweeps), (1, 0))
        self.assertIn('container sim', text)
        status, sweeps, text = self.main(argv, {'side_effect': RuntimeError('no daemon')})
        self.assertEqual((status, sweeps), (1, 0))
        self.assertIn('no daemon', text)

    def test_one_case_runs_as_before(self):
        self.assertEqual(self.main(['x', 'handshake', 'ngtcp2', '/q'],
                                   {'side_effect': AssertionError})[:2], (0, 0))


class UsageTest(unittest.TestCase):
    def test_usage_refuses_unknown_case_or_peer(self):
        with contextlib.redirect_stderr(io.StringIO()) as err:
            self.assertEqual(runner.main(['x', 'nonesuch', 'quic-go', '/bin/true']), 2)
            self.assertEqual(runner.main(['x', 'handshake', 'nonesuch', '/bin/true']), 2)
            self.assertEqual(runner.main(['x', 'handshake', 'quic-go']), 2)
            # http3 is hello_web_qns's: without it the case is refused, not run on quic_hq.
            self.assertEqual(runner.main(['x', 'http3', 'quic-go', '/bin/true']), 2)
            self.assertEqual(runner.main(['x', '--sweep']), 2)
        self.assertIn('usage: interop_runner.py CASE PEER QUIC_HQ', err.getvalue())


if __name__ == '__main__':
    unittest.main()
