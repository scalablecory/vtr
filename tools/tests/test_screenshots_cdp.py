"""tools/screenshots/cdp.py: the pipe's framing, which events are errors on the page, and
the client against a stand-in browser on fds 3 and 4 (fake_cdp_browser.py: no Chromium).
Mutations: tools/tests/screenshots_mutations.json."""
import base64
import importlib.util
import json
from pathlib import Path
import stat
import tempfile
import unittest

_PATH = Path(__file__).resolve().parents[1] / 'screenshots' / 'cdp.py'
_SPEC = importlib.util.spec_from_file_location('vtr_screenshots_cdp', _PATH)
cdp = importlib.util.module_from_spec(_SPEC)
_SPEC.loader.exec_module(cdp)
FAKE = Path(__file__).resolve().parent / 'fake_cdp_browser.py'

TARGETS = {'targetInfos': [{'type': 'service_worker', 'targetId': 'W'},
                           {'type': 'page', 'targetId': 'P'}]}


class FramesTest(unittest.TestCase):
    def test_whole_messages_are_decoded_and_the_rest_kept(self):
        got, rest = cdp.frames(b'{"id":1}\0{"id":2}\0{"id"')
        self.assertEqual(got, [{'id': 1}, {'id': 2}])
        self.assertEqual(rest, b'{"id"')

    def test_empty_messages_are_skipped(self):
        self.assertEqual(cdp.frames(b'\0{"id":3}\0'), ([{'id': 3}], b''))


def event(method, **params):
    return {'method': method, 'params': params}


class ErrorOfTest(unittest.TestCase):
    def test_an_exception_names_its_description_and_place(self):
        line = cdp.error_of(event('Runtime.exceptionThrown', exceptionDetails={
            'text': 'Uncaught', 'url': 'http://x/', 'lineNumber': 7,
            'exception': {'description': 'TypeError: m.uptime is undefined'}}))
        self.assertEqual(line, 'exception: TypeError: m.uptime is undefined (http://x/:7)')

    def test_an_exception_without_a_description_gives_its_text(self):
        line = cdp.error_of(event('Runtime.exceptionThrown', exceptionDetails={
            'text': 'Uncaught 404'}))
        self.assertEqual(line, 'exception: Uncaught 404 (:)')

    def test_console_error_and_assert_count_and_log_does_not(self):
        self.assertEqual(cdp.error_of(event('Runtime.consoleAPICalled', type='error', args=[
            {'type': 'string', 'value': 'boom'}, {'type': 'object', 'description': 'Obj'}])),
            'console.error: boom Obj')
        self.assertEqual(cdp.error_of(event('Runtime.consoleAPICalled', type='assert')),
                         'console.assert: ')
        self.assertIsNone(cdp.error_of(event('Runtime.consoleAPICalled', type='log')))
        self.assertIsNone(cdp.error_of(event('Runtime.consoleAPICalled', type='warning')))

    def test_a_browser_log_error_counts_and_a_warning_does_not(self):
        self.assertEqual(cdp.error_of(event('Log.entryAdded', entry={
            'level': 'error', 'text': 'Failed to load resource', 'url': 'http://x/a'})),
            'log: Failed to load resource http://x/a')
        self.assertIsNone(cdp.error_of(event('Log.entryAdded', entry={'level': 'warning'})))

    def test_a_failed_request_counts_unless_cancelled(self):
        self.assertEqual(cdp.error_of(event('Network.loadingFailed', requestId='9',
                                            errorText='net::ERR_EMPTY_RESPONSE')),
                         'failed request 9: net::ERR_EMPTY_RESPONSE')
        self.assertIsNone(cdp.error_of(event('Network.loadingFailed', requestId='9',
                                             canceled=True)))

    def test_a_response_of_400_or_more_counts(self):
        self.assertEqual(cdp.error_of(event('Network.responseReceived', response={
            'status': 400, 'url': 'http://x/stability'})), 'HTTP 400: http://x/stability')
        self.assertIsNone(cdp.error_of(event('Network.responseReceived', response={
            'status': 399, 'url': 'http://x/'})))

    def test_other_events_are_not_errors(self):
        self.assertIsNone(cdp.error_of(event('Page.loadEventFired')))


class FakeBrowser:
    """A stand-in shell answering SCRIPT ({method: [result, events]}); `heard()` lists
    the commands it got."""

    def __init__(self, script):
        self.dir = tempfile.TemporaryDirectory()
        d = Path(self.dir.name)
        (d / 'script.json').write_text(json.dumps(script))
        self.log = d / 'heard'
        self.log.write_text('')
        self.shell = d / 'shell'
        self.shell.write_text('#!/bin/sh\nexec python3 -I %s %s %s\n' % (
            FAKE, d / 'script.json', self.log))
        self.shell.chmod(self.shell.stat().st_mode | stat.S_IXUSR)
        self.browser = cdp.Browser(str(self.shell), 640, 480, str(d / 'profile'))

    def heard(self):
        return [json.loads(line) for line in self.log.read_text().splitlines()]

    def close(self):
        self.browser.close()
        self.dir.cleanup()


class BrowserTest(unittest.TestCase):
    def fake(self, script):
        fake = FakeBrowser(script)
        self.addCleanup(fake.close)
        return fake

    def test_a_result_comes_back_and_the_events_before_it_are_kept(self):
        f = self.fake({'A.b': [{'x': 1}, [event('E.one'), event('E.two')]]})
        self.assertEqual(f.browser.call('A.b', {'p': 2}), {'x': 1})
        self.assertEqual([e['method'] for e in f.browser.events], ['E.one', 'E.two'])
        self.assertEqual(f.heard(), [{'id': 1, 'method': 'A.b', 'params': {'p': 2}}])

    def test_each_command_has_its_own_id(self):
        f = self.fake({'A.b': [{}, []]})
        f.browser.call('A.b')
        f.browser.call('A.b')
        self.assertEqual([c['id'] for c in f.heard()], [1, 2])

    def test_an_error_answer_is_raised(self):
        f = self.fake({})
        with self.assertRaisesRegex(RuntimeError, 'A.b: no A.b'):
            f.browser.call('A.b')

    def test_a_silent_browser_times_out(self):
        f = self.fake({})
        with self.assertRaisesRegex(RuntimeError, 'did not answer in time'):
            f.browser.call('Fake.silent', timeout=0.3)

    def test_a_browser_that_goes_away_is_reported(self):
        f = self.fake({})
        with self.assertRaisesRegex(RuntimeError, 'closed its pipe'):
            f.browser.call('Fake.exit', timeout=10)

    def test_attach_takes_the_page_and_enables_the_error_domains(self):
        f = self.fake({'Target.getTargets': [TARGETS, []],
                       'Target.attachToTarget': [{'sessionId': 'S'}, []],
                       'Page.enable': [{}, []], 'Runtime.enable': [{}, []],
                       'Log.enable': [{}, []], 'Network.enable': [{}, []]})
        f.browser.attach()
        heard = f.heard()
        self.assertNotIn('sessionId', heard[0])
        self.assertEqual(heard[1]['params'], {'targetId': 'P', 'flatten': True})
        self.assertNotIn('sessionId', heard[1])
        self.assertEqual([(c['method'], c.get('sessionId')) for c in heard[2:]], [
            ('Page.enable', 'S'), ('Runtime.enable', 'S'), ('Log.enable', 'S'),
            ('Network.enable', 'S')])

    def test_a_browser_with_no_page_is_refused(self):
        f = self.fake({'Target.getTargets': [{'targetInfos': [TARGETS['targetInfos'][0]]},
                                             []]})
        with self.assertRaisesRegex(RuntimeError, 'has no page'):
            f.browser.attach()

    def test_navigate_waits_for_the_load_event(self):
        # The load event comes after the command's answer: navigate reads until it arrives.
        f = self.fake({'Page.navigate': [{'frameId': 'F'}, [event('Network.requestWillBeSent')],
                                         [event('Page.frameNavigated'),
                                          event('Page.loadEventFired')]]})
        f.browser.navigate('http://x/', timeout=10)
        self.assertEqual([e['method'] for e in f.browser.events], [
            'Network.requestWillBeSent', 'Page.frameNavigated', 'Page.loadEventFired'])

    def test_navigate_without_the_load_event_times_out(self):
        f = self.fake({'Page.navigate': [{'frameId': 'F'}, []]})
        with self.assertRaisesRegex(RuntimeError, 'did not answer in time'):
            f.browser.navigate('http://x/', timeout=0.5)

    def test_a_navigation_that_fails_is_reported(self):
        f = self.fake({'Page.navigate': [{'errorText': 'net::ERR_CONNECTION_REFUSED'}, []]})
        with self.assertRaisesRegex(RuntimeError, 'ERR_CONNECTION_REFUSED'):
            f.browser.navigate('http://x/', timeout=10)

    def test_errors_lists_only_the_error_events(self):
        f = self.fake({'A.b': [{}, [event('Runtime.consoleAPICalled', type='log'),
                                    event('Log.entryAdded', entry={'level': 'error',
                                                                   'text': 't', 'url': 'u'})]]})
        f.browser.call('A.b')
        self.assertEqual(f.browser.errors(), ['log: t u'])

    def test_evaluate_returns_the_value_and_raises_on_an_exception(self):
        f = self.fake({'Runtime.evaluate': [{'result': {'value': [1, 'a']}}, []]})
        self.assertEqual(f.browser.evaluate('x'), [1, 'a'])
        self.assertEqual(f.heard()[0]['params'], {'expression': 'x', 'returnByValue': True})
        g = self.fake({'Runtime.evaluate': [{'result': {}, 'exceptionDetails': {
            'text': 'Uncaught'}}, []]})
        with self.assertRaisesRegex(RuntimeError, 'Uncaught'):
            g.browser.evaluate('y')

    def test_the_screenshot_is_as_tall_as_the_content(self):
        f = self.fake({'Page.getLayoutMetrics': [{'cssContentSize': {'height': 812.25}}, []],
                       'Emulation.setDeviceMetricsOverride': [{}, []],
                       'Page.captureScreenshot': [{'data': base64.b64encode(b'PNG').decode()},
                                                  []]})
        self.assertEqual(f.browser.screenshot(800), b'PNG')
        self.assertEqual(f.heard()[1]['params'], {'width': 800, 'height': 813,
                                                  'deviceScaleFactor': 1, 'mobile': False})


class Page:
    """wait_until's page: each evaluate returns the next of VALUES."""

    def __init__(self, values):
        self.values = list(values)

    def evaluate(self, expression):
        return self.values.pop(0)


class WaitUntilTest(unittest.TestCase):
    def wait(self, values, timeout, ticks):
        page, clock, slept = Page(values), iter(ticks), []
        value = cdp.Browser.wait_until(page, 'e', timeout, pause=0.5,
                                       clock=lambda: next(clock), sleep=slept.append)
        return value, slept

    def test_it_returns_once_every_name_is_true(self):
        value, slept = self.wait([{'a': True, 'b': False}, {'a': True, 'b': 1}], 10, [0, 1, 2])
        self.assertEqual(value, {'a': True, 'b': 1})
        self.assertEqual(slept, [0.5])

    def test_the_names_still_false_at_the_timeout_are_reported(self):
        with self.assertRaisesRegex(RuntimeError, r'not filled after 10 s: b, c$'):
            self.wait([{'a': 1, 'c': 0, 'b': 0}] * 3, 10, [0, 5, 10])

    def test_it_tries_again_until_the_deadline(self):
        value, _ = self.wait([{'a': 0}, {'a': 1}], 10, [0, 9.9])
        self.assertEqual(value, {'a': 1})


if __name__ == '__main__':
    unittest.main()
