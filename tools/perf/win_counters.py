"""The WSL half of the hardware counter runner (runner.ps1), for uprof.py. Decision 0223.

recording() has the installed, elevated runner count while its body runs the program, which
is not elevated. totals() checks what came back and adds up the program's threads.
"""
import contextlib
import json
import math
import os
from pathlib import Path
import shutil
import subprocess
import time

SCHTASKS = '/mnt/c/Windows/System32/schtasks.exe'
RUNNER = Path('/mnt/c/Program Files/vtr-counters')
TASK = r'\vtr\counters-runner'
# Names of `wpr.exe -pmcsources`; the processor has six counters.
DEFAULT = ('TotalCycles', 'InstructionRetired', 'BranchInstructions', 'BranchMispredictions',
           'DcacheAccesses', 'DcacheMisses')
START_S = 30  # for the runner to compile its reader and start the trace
READ_S = 120  # for it to stop the trace and read it
SECONDS_MAX = 600  # that the runner records
OLD_STOP_S = 3600


def start_task():
    subprocess.run([SCHTASKS, '/run', '/tn', TASK], cwd='/mnt/c', check=True, timeout=30,
                   stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL)


def wsl_path(windows):
    return Path(subprocess.check_output(['wslpath', '-u', windows], text=True).strip())


def installed(runner):
    return (runner / 'config.json').is_file()


def require(runner, seconds):
    if not installed(runner):
        raise ValueError('the counter runner is not installed (tools/perf/counters/install.ps1)')
    if seconds > SECONDS_MAX:
        raise ValueError(f'the counter runner records {SECONDS_MAX} s at most')


def load(path):
    return json.loads(path.read_text(encoding='utf-8-sig'))


def modified(path):
    return path.stat().st_mtime_ns if path.exists() else None


def wait_for(done, seconds, what):
    deadline = time.monotonic() + seconds
    while not done():
        if time.monotonic() > deadline:
            raise ValueError(f'the counter runner did not {what} in {seconds} s')
        time.sleep(0.05)


@contextlib.contextmanager
def recording(runner, program, names, seconds, saved):
    """Counts `program` (a file name) while the body runs; the result is copied to `saved`."""
    require(runner, seconds)
    inbox = wsl_path(load(runner / 'config.json')['inbox'])
    inbox.mkdir(parents=True, exist_ok=True)
    for old in inbox.glob('*.stop'):  # left by failures: see below
        if time.time() - old.stat().st_mtime > OLD_STOP_S:
            old.unlink()
    name = f'c{time.time_ns() // 1000000}-{os.getpid()}'
    out, stop = runner / 'out', inbox / (name + '.stop')
    result, refused = out / name / 'result.json', out / 'result.json'
    before = modified(refused)  # a refused request has no folder of its own
    part = inbox / 'request.part'
    part.write_text(json.dumps({'id': name, 'program': program, 'counters': list(names),
                                'seconds': math.ceil(seconds)}))
    part.replace(inbox / 'request.json')

    def started():
        for path in (result, refused):
            if path.exists() and (path == result or modified(path) != before):
                raise ValueError('the counter runner: ' + load(path)['error'])
        return (out / name / 'started').exists()

    # After a failure the stop file stays, for a runner that has yet to look for it.
    try:
        start_task()
        wait_for(started, START_S, 'start')
        yield
    finally:
        stop.touch()
    wait_for(result.exists, READ_S, 'finish')
    stop.unlink()
    shutil.copyfile(result, saved)


def totals(saved, folder):
    """{counter: count} of the threads whose program is in `folder` (a Windows path)."""
    result = load(saved)
    if not result['ok']:
        raise ValueError('the counter runner: ' + result['error'])
    if result['ended'] != 'stopped':
        raise ValueError('the counter runner stopped before the program ended: ' + result['ended'])
    # The kernel names a volume where a path has its drive: \Device\HarddiskVolume3\Users.
    tail = folder[2:].lower().rstrip('\\')
    threads = [t for t in result['threads']
               if t['image'].lower().rpartition('\\')[0].endswith(tail)]
    counts = [sum(t['counts'][i] for t in threads) for i in range(len(result['counters']))]
    if not threads or not any(counts):
        raise ValueError('nothing was counted for the program')
    return dict(zip(result['counters'], counts))


def metrics(counts, iterations):
    """What to print: the counts, those of one iteration when it is known, and their ratios."""
    said = {}
    for name, count in counts.items():
        said[name] = str(count) + (f' ({count / iterations:.4g}/op)' if iterations else '')
    for label, part, whole in (
            ('IPC', 'InstructionRetired', 'TotalCycles'),
            ('Mispredicted', 'BranchMispredictions', 'BranchInstructions'),
            ('Dcache missed', 'DcacheMisses', 'DcacheAccesses')):
        if counts.get(whole) and part in counts:
            ratio = counts[part] / counts[whole]
            said[label] = f'{ratio:.2f}' if label == 'IPC' else f'{ratio:.3%}'
    return said
