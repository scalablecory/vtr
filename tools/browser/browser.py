"""A headless browser that opens one address and ends: Edge on Windows, from WSL, or
Playwright's Chromium shell on Linux. Never a window, and never a person's profile: each run
has an empty one of its own, deleted after it."""
import contextlib
import glob
import os
import shutil
import subprocess
import tempfile
import time

EDGE = '/mnt/c/Program Files (x86)/Microsoft/Edge/Application/msedge.exe'
# As tools/screenshots/screenshots.py finds it.
SHELLS = '~/.cache/ms-playwright/chromium_headless_shell-*/*/chrome-headless-shell'
WINDOWS = '/mnt/c/Windows/System32/'
# --headless=new: without it msedge.exe would open a window.
# TcpPortRandomizationWin: the browser asks Windows for a random port for each connection, and about
# one in 14,000 then ends with "no buffer space" (10055) before it is sent, so that a page lacked a
# file; without it, none of 120,000 did.
OPTIONS = ('--headless=new', '--disable-gpu', '--no-first-run', '--no-default-browser-check',
           '--disable-background-networking', '--disable-component-update', '--disable-sync',
           '--disable-extensions', '--mute-audio', '--disable-features=TcpPortRandomizationWin')
# The color profile of a screen: a page sees it as the media feature color-gamut.
SCREENS = {'srgb': 'srgb', 'p3': 'display-p3-d65'}


def find():
    """The browser to run, 'edge' or a path, or None."""
    if os.path.exists(EDGE) and shutil.which('wslpath'):
        return 'edge'
    shells = sorted(glob.glob(os.path.expanduser(SHELLS)))
    return shells[-1] if shells else None


def said_by(argv, cwd=None):
    """What a short command prints."""
    return subprocess.run(argv, cwd=cwd, capture_output=True, text=True, timeout=30,
                          check=True).stdout.strip()


def windows_temp():
    """The Windows user's folder for temporary files, as a path here."""
    return said_by(['wslpath', '-u',
                    said_by([WINDOWS + 'cmd.exe', '/d', '/c', 'echo %TEMP%'], cwd='/mnt/c')])


def end_windows(name):
    """Ends the Edge processes whose command line has NAME, the folder made for one run: ending
    the process here does not end those on Windows."""
    script = ("Get-CimInstance Win32_Process -Filter \"Name='msedge.exe'\" | Where-Object "
              "{ $_.CommandLine -like '*%s*' } | ForEach-Object { Stop-Process -Force -Id "
              "$_.ProcessId -ErrorAction SilentlyContinue }" % name)
    subprocess.run([WINDOWS + 'WindowsPowerShell/v1.0/powershell.exe', '-NoProfile',
                    '-NonInteractive', '-Command', script], cwd='/mnt/c', timeout=60,
                   capture_output=True, check=False)


def remove(folder, attempts=40, pause=0.25):
    """Deletes FOLDER, whose files a browser that just ended holds for a moment. False when it
    is still there."""
    for _ in range(attempts):
        shutil.rmtree(folder, ignore_errors=True)
        if not os.path.exists(folder):
            return True
        time.sleep(pause)
    return False


@contextlib.contextmanager
def run_folder(browser):
    """A new empty folder for one run, deleted after it."""
    folder = tempfile.mkdtemp(prefix='vtr-browser-',
                              dir=windows_temp() if browser == 'edge' else None)
    try:
        yield folder
    finally:
        if not remove(folder):
            print('browser: could not delete ' + folder)


class Tools:
    """The debugging port of one visit, for a page that asks its own browser what a screen
    reader gets (tree.js). Such a browser does not end by itself: the visit ends when DONE() is
    true, or when REACHED() is not after a while, since the browser then found nobody."""

    def __init__(self, reached, done, patience=10):
        self.reached = reached
        self.done = done
        self.patience = patience
        self.folder = None  # of the visit

    def address(self):
        """Where the port listens, or None as long as the browser has not said so."""
        try:
            with open(os.path.join(self.folder, 'profile', 'DevToolsActivePort'),
                      encoding='utf-8') as f:
                port, path = f.read().split()
        except (OSError, TypeError, ValueError):
            return None
        return 'ws://127.0.0.1:%s%s' % (port, path)

    def wait(self, run, timeout):
        """True when RUN, the browser, ended or the page is done; False after TIMEOUT."""
        begun = time.monotonic()
        while run.poll() is None and not self.done():
            spent = time.monotonic() - begun
            if spent > timeout or (spent > self.patience and not self.reached()):
                return False
            time.sleep(0.05)
        return True


def command(browser, inside, url, shot, size, screen=None, tools=None, looks=()):
    """The command line that opens URL, with its files in INSIDE, the folder's name to the
    browser. With TOOLS its debugging port is open to this machine and to URL's site alone."""
    slash = '\\' if browser == 'edge' else '/'
    # The shell's sandbox needs rights that a container's user lacks; it opens our pages only.
    argv = [EDGE] if browser == 'edge' else [browser, '--no-sandbox']
    argv += [*OPTIONS, '--user-data-dir=' + inside + slash + 'profile',
             '--window-size=%d,%d' % size]
    if screen:
        argv.append('--force-color-profile=' + SCREENS[screen])
    for name, number in (('dark', 0), ('light', 1)):
        if name in looks:
            argv.append('--blink-settings=preferredColorScheme=%d' % number)
    if 'calm' in looks:
        argv.append('--force-prefers-reduced-motion')
    if shot and 'bars' not in looks:  # a tested page has them, with the room that they take
        argv.append('--hide-scrollbars')
    if tools:
        site = '/'.join(url.split('/')[:3])
        return [*argv, '--remote-debugging-port=0', '--remote-allow-origins=' + site, url]
    # Either ends the browser when the page has loaded, and hangs beside a debugging port.
    argv.append('--screenshot=' + inside + slash + 'shot.png' if shot else '--dump-dom')
    return [*argv, url]


def visit(browser, url, timeout, shot=None, size=(1280, 900), screen=None, tools=None,
          looks=()):
    """Opens URL and returns True when the page has loaded, or False after TIMEOUT seconds, with
    the browser ended. With SHOT, a path, writes a picture of the page there. SCREEN, a key of
    SCREENS, is what the browser takes its screen for. With TOOLS, a Tools, the visit ends as
    that says, and there is no picture. LOOKS has any of 'light' or 'dark' and 'calm', less
    motion, what the person asked their system for, and 'bars', scroll bars in a picture."""
    with run_folder(browser) as folder:
        inside = said_by(['wslpath', '-w', folder]) if browser == 'edge' else folder
        if tools:
            tools.folder = folder
        run = subprocess.Popen(command(browser, inside, url, shot, size, screen, tools,
                                       looks),
                               cwd=folder, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                               stderr=subprocess.DEVNULL)
        try:
            if tools:
                ended = tools.wait(run, timeout)
            else:
                run.wait(timeout)
                ended = True
        except subprocess.TimeoutExpired:
            ended = False
        finally:
            if run.poll() is None:
                run.kill()
                run.wait()
                if browser == 'edge':
                    end_windows(os.path.basename(folder))
        taken = os.path.join(folder, 'shot.png')
        if shot and os.path.exists(taken):
            shutil.copyfile(taken, shot)
        return ended
