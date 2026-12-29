"""A temporary directory for each test that `check.py test` runs, so that what the test leaves there
can be named: files of an example and folders of browsers had gathered in the system's for days.

A test finds it in TMPDIR, a Windows program in TMP and TEMP, in the Windows user's own directory
(what else it does there, by a path of its own, nobody sees). All of a run are in one directory of
tools/netns/run_dir.py, which goes with the process. What a failed test left stays until the
next run of tests of this checkout: a test that was killed has its log there."""
import functools
import itertools
import os
import shutil
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, 'tools', 'netns'))
import run_dir  # noqa: E402

NAMED = 5
number = itertools.count(1)


@functools.cache
def base(windows):
    """The directory of this process's tests; None where Windows does not say where its own is."""
    if not windows:
        return open_to_all(run_dir.make('t'))
    try:
        said = subprocess.run(['cmd.exe', '/d', '/c', 'echo %TEMP%'], cwd='/mnt/c', timeout=30,
                              capture_output=True, text=True, check=True).stdout.strip()
        return run_dir.make('t', base=subprocess.run(
            ['wslpath', '-u', said], timeout=30, capture_output=True, text=True,
            check=True).stdout.strip())
    except (OSError, subprocess.SubprocessError):
        return None


def open_to_all(path):
    """As /tmp is: a server that a test starts as somebody else writes there too."""
    os.chmod(path, 0o1777)
    return path


def given(preset, env=None):
    """(the environment of a test of `preset`, made from `env` or this process's; its directory,
    or None when it gets none)."""
    windows = preset.startswith('windows-')
    there = base(windows)
    if not there:
        return env, None
    folder = None
    while not folder:
        try:
            os.mkdir(made := os.path.join(there, str(next(number))))
            folder = made
        except FileExistsError:  # of a test on another preset, whose process counts too
            pass
    env = dict(os.environ if env is None else env)
    if windows:
        env.update(TMP=folder, TEMP=folder, WSLENV=':'.join(filter(None, [
            env.get('WSLENV'), 'TMP/p', 'TEMP/p'])))
    else:
        env['TMPDIR'] = open_to_all(folder)
    return env, folder


def left(folder, keep):
    """The line that names what a test left in `folder`, or None. It is deleted, but with
    `keep`."""
    names = sorted(os.listdir(folder)) if folder else []
    if names and keep:
        run_dir.keep(os.path.dirname(folder))
    elif folder:
        shutil.rmtree(folder, ignore_errors=True)
    return names and '%s%s%s' % (', '.join(names[:NAMED]), ' and %d more' % (
        len(names) - NAMED) if len(names) > NAMED else '', ', in ' + folder if keep else '') or None
