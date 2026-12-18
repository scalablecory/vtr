"""A minimal Chrome DevTools Protocol client over --remote-debugging-pipe (no websocket, no
Playwright package): it drives Playwright's headless Chromium shell to load a live page,
watch its console and network for errors, read its DOM, and take its picture. Used by
screenshots.py for hello-web's dashboard; tests: tools/tests/test_screenshots_cdp.py.

The pipe carries JSON messages, each ended by a NUL byte: the browser reads commands on
its fd 3 and writes results and events on its fd 4. One page target is attached in flat
mode, so each command names its session."""
import base64
import fcntl
import json
import os
import select
import signal
import subprocess
import time

# The events that are errors on the page, each as one line: a script exception, an error
# on the console (console.error or the browser's own, a failed load among them), a request
# that failed (DNS, connection, a reset stream) or a response of status 400 or more.
ERROR_EVENTS = ('Runtime.exceptionThrown', 'Runtime.consoleAPICalled', 'Log.entryAdded',
                'Network.loadingFailed', 'Network.responseReceived')


def frames(buffer):
    """(the whole messages in BUFFER, decoded, and the bytes left after the last NUL)."""
    *whole, rest = buffer.split(b'\0')
    return [json.loads(m) for m in whole if m], rest


def error_of(event):
    """The line that EVENT (a CDP event message) says is an error on the page, or None."""
    method, p = event.get('method'), event.get('params', {})
    if method == 'Runtime.exceptionThrown':
        d = p.get('exceptionDetails', {})
        what = d.get('exception', {}).get('description') or d.get('text', '')
        return 'exception: %s (%s:%s)' % (what, d.get('url', ''), d.get('lineNumber', ''))
    if method == 'Runtime.consoleAPICalled' and p.get('type') in ('error', 'assert'):
        args = ' '.join(str(a.get('value', a.get('description', ''))) for a in p.get('args', []))
        return 'console.%s: %s' % (p['type'], args)
    if method == 'Log.entryAdded' and p.get('entry', {}).get('level') == 'error':
        e = p['entry']
        return 'log: %s %s' % (e.get('text', ''), e.get('url', ''))
    if method == 'Network.loadingFailed' and not p.get('canceled'):
        return 'failed request %s: %s' % (p.get('requestId'), p.get('errorText', ''))
    if method == 'Network.responseReceived' and p.get('response', {}).get('status', 0) >= 400:
        r = p['response']
        return 'HTTP %d: %s' % (r['status'], r.get('url', ''))
    return None


class Browser:
    """One headless Chromium shell driven over its pipe; a context manager that kills it.
    SHELL: the chrome-headless-shell binary; WIDTH x HEIGHT its window."""

    def __init__(self, shell, width, height, profile):
        to_browser, self._in = os.pipe()  # we write commands on _in; it reads fd 3
        self._out, from_browser = os.pipe()  # it writes fd 4; we read _out
        # The browser's ends moved to fds 10 and up, so that the dup2 onto 3 and 4 in the
        # child cannot overwrite one with the other.
        high = [fcntl.fcntl(fd, fcntl.F_DUPFD_CLOEXEC, 10) for fd in (to_browser, from_browser)]
        for fd in (to_browser, from_browser):
            os.close(fd)

        def fds():  # in the child, before exec: no other thread runs in it
            os.dup2(high[0], 3)
            os.dup2(high[1], 4)
        try:
            # A session of its own: close() stops the browser's helper processes with it.
            self.proc = subprocess.Popen(
                [shell, '--remote-debugging-pipe', '--no-sandbox', '--hide-scrollbars',
                 '--force-device-scale-factor=1', '--window-size=%d,%d' % (width, height),
                 '--user-data-dir=' + profile, 'about:blank'],
                pass_fds=(3, 4), preexec_fn=fds, start_new_session=True,
                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        finally:
            for fd in high:
                os.close(fd)
        self._next, self._rest, self._queue, self.events, self.session = 0, b'', [], [], None

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.close()

    def close(self, grace=5):
        """Closes the pipe, which ends the browser; past GRACE seconds its process group
        is killed. Returns once it has exited."""
        for fd in (self._in, self._out):
            try:
                os.close(fd)
            except OSError:
                pass
        try:
            self.proc.wait(grace)
        except subprocess.TimeoutExpired:
            pass
        try:
            os.killpg(self.proc.pid, signal.SIGKILL)  # the helpers, and the browser if left
        except ProcessLookupError:
            pass
        self.proc.wait()

    def _message(self, deadline):
        """The next message, read by DEADLINE (monotonic) when none is queued (one read
        can bring several); a RuntimeError when the browser is silent until then or has
        gone."""
        while not self._queue:
            left = deadline - time.monotonic()
            if left <= 0:
                raise RuntimeError('the browser did not answer in time')
            ready, _, _ = select.select([self._out], [], [], left)
            if not ready:
                continue
            data = os.read(self._out, 1 << 20)
            if not data:
                raise RuntimeError('the browser closed its pipe (exit %s)' % self.proc.poll())
            self._queue, self._rest = frames(self._rest + data)
        return self._queue.pop(0)

    def call(self, method, params=None, timeout=30, session=True):
        """Sends a command (on the attached page's session unless SESSION is False) and
        waits for its result, keeping the events that arrive meanwhile in `events`."""
        self._next += 1
        message = {'id': self._next, 'method': method, 'params': params or {}}
        if session and self.session:
            message['sessionId'] = self.session
        os.write(self._in, json.dumps(message).encode() + b'\0')
        deadline = time.monotonic() + timeout
        while True:
            m = self._message(deadline)
            if m.get('id') == self._next:
                if 'error' in m:
                    raise RuntimeError('%s: %s' % (method, m['error'].get('message')))
                return m.get('result', {})
            if 'method' in m:
                self.events.append(m)

    def attach(self):
        """Attaches to the first page target and enables the domains whose events
        error_of reads."""
        pages = [t for t in self.call('Target.getTargets', session=False)['targetInfos']
                 if t['type'] == 'page']
        if not pages:
            raise RuntimeError('the browser has no page')
        self.session = self.call('Target.attachToTarget', {
            'targetId': pages[0]['targetId'], 'flatten': True}, session=False)['sessionId']
        for domain in ('Page', 'Runtime', 'Log', 'Network'):
            self.call(domain + '.enable')

    def navigate(self, url, timeout=30):
        """Loads URL in the page and waits for its load event: a RuntimeError when the
        navigation fails or the event does not come within TIMEOUT seconds."""
        result = self.call('Page.navigate', {'url': url}, timeout)
        if result.get('errorText'):
            raise RuntimeError('loading %s: %s' % (url, result['errorText']))
        deadline = time.monotonic() + timeout
        seen = len(self.events)
        while not any(e['method'] == 'Page.loadEventFired' for e in self.events[seen:]):
            m = self._message(deadline)
            if 'method' in m:
                self.events.append(m)

    def errors(self):
        """Each error the page has had so far, as error_of words it."""
        return [line for line in map(error_of, self.events) if line]

    def evaluate(self, expression):
        """The value of a JavaScript expression in the page (JSON-serializable)."""
        result = self.call('Runtime.evaluate', {'expression': expression,
                                                'returnByValue': True})
        if 'exceptionDetails' in result:
            raise RuntimeError('evaluating %r: %s' % (
                expression[:60], result['exceptionDetails'].get('text')))
        return result['result'].get('value')

    def wait_until(self, expression, timeout, pause=0.5, clock=time.monotonic,
                   sleep=time.sleep):
        """Evaluates EXPRESSION (an object of named booleans) until each is true: the last
        value. A RuntimeError naming the ones still false at TIMEOUT seconds."""
        deadline = clock() + timeout
        while True:
            value = self.evaluate(expression)
            missing = sorted(k for k, v in value.items() if not v)
            if not missing:
                return value
            if clock() >= deadline:
                raise RuntimeError('not filled after %d s: %s' % (timeout, ', '.join(missing)))
            sleep(pause)

    def screenshot(self, width):
        """The page WIDTH pixels wide and as tall as its content, as PNG bytes."""
        size = self.call('Page.getLayoutMetrics')['cssContentSize']
        self.call('Emulation.setDeviceMetricsOverride', {
            'width': width, 'height': int(size['height'] + 0.999), 'deviceScaleFactor': 1,
            'mobile': False})
        return base64.b64decode(self.call('Page.captureScreenshot', {'format': 'png'})['data'])
