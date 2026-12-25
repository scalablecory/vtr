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
OPTIONS = ('--headless=new', '--disable-gpu', '--no-first-run', '--no-default-browser-check',
           '--disable-background-networking', '--disable-component-update', '--disable-sync',
           '--disable-extensions', '--mute-audio', '--hide-scrollbars')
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


def command(browser, inside, url, shot, size, screen=None):
    """The command line that opens URL, with its files in INSIDE, the folder's name to the
    browser."""
    slash = '\\' if browser == 'edge' else '/'
    # The shell's sandbox needs rights that a container's user lacks; it opens our pages only.
    argv = [EDGE] if browser == 'edge' else [browser, '--no-sandbox']
    argv += [*OPTIONS, '--user-data-dir=' + inside + slash + 'profile',
             '--window-size=%d,%d' % size]
    if screen:
        argv.append('--force-color-profile=' + SCREENS[screen])
    # Either ends the browser when the page has loaded.
    argv.append('--screenshot=' + inside + slash + 'shot.png' if shot else '--dump-dom')
    return [*argv, url]


def visit(browser, url, timeout, shot=None, size=(1280, 900), screen=None):
    """Opens URL and returns True when the page has loaded, or False after TIMEOUT seconds, with
    the browser ended. With SHOT, a path, writes a picture of the page there. SCREEN, a key of
    SCREENS, is what the browser takes its screen for."""
    with run_folder(browser) as folder:
        inside = said_by(['wslpath', '-w', folder]) if browser == 'edge' else folder
        run = subprocess.Popen(command(browser, inside, url, shot, size, screen), cwd=folder,
                               stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                               stderr=subprocess.DEVNULL)
        try:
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
