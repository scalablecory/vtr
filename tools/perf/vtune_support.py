"""Artifact and process helpers of vtune.py and uprof.py. See decision 0118."""
import csv
import contextlib
import hashlib
import json
import math
import os
from pathlib import Path
import signal
import subprocess
import time


def digest(path):
    with open(path, 'rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def save(path, value):
    path.write_text(json.dumps(value, indent=2, sort_keys=True) + '\n')


def interrupt_sigterm(signum, frame):
    raise InterruptedError('SIGTERM received')


@contextlib.contextmanager
def terminating():
    """Translate job cancellation into the same cleanup path as an exception."""
    previous = signal.signal(signal.SIGTERM, interrupt_sigterm)
    try:
        yield
    finally:
        signal.signal(signal.SIGTERM, previous)


def execute(argv, directory, stem, timeout, env, cwd):
    """Save output to disk; kill and reap the process group on timeout/interruption."""
    started = time.monotonic()
    with terminating(), (directory / (stem + '.stdout')).open('wb') as out, \
            (directory / (stem + '.stderr')).open('wb') as err:
        process = subprocess.Popen(argv, stdout=out, stderr=err, cwd=cwd, env=env,
                                   start_new_session=True)
        try:
            code = process.wait(timeout=timeout)
        except BaseException:
            # The application and VTune helpers inherit the collector's process group.
            try:
                os.killpg(process.pid, signal.SIGKILL)
            except ProcessLookupError:
                pass
            process.wait()
            raise
    return {'argv': argv, 'returncode': code, 'seconds': time.monotonic() - started}


def text_command(argv, cwd):
    return subprocess.check_output(argv, cwd=cwd, text=True).strip()


def snapshot(root, output, binary, inputs, build_dir):
    """Retain source state and input identities, without dumping the environment."""
    status = text_command(['git', 'status', '--porcelain=v1', '--untracked-files=all'], root)
    with (output / 'source.patch').open('wb') as stream:
        subprocess.run(['git', 'diff', 'HEAD', '--binary'], cwd=root, stdout=stream, check=True)
    files = [Path(binary), *inputs]
    cache = build_dir / 'CMakeCache.txt'
    if cache.is_file():
        (output / 'CMakeCache.txt').write_bytes(cache.read_bytes())
        files.append(cache)
    return {
        'revision': text_command(['git', 'rev-parse', 'HEAD'], root),
        'source_status': status,
        'source_patch_sha256': digest(output / 'source.patch'),
        'untracked_sha256': {
            p: digest(root / p) for p in text_command(
                ['git', 'ls-files', '--others', '--exclude-standard'], root).splitlines()
            if (root / p).is_file()},
        'files': {str(p): digest(p) for p in files},
        'build_dir': str(build_dir),
    }


def machine(cpu):
    data = {'kernel': os.uname().release, 'host': os.uname().nodename,
            'affinity_available': sorted(os.sched_getaffinity(0)), 'cpu': cpu}
    cpuinfo = Path('/proc/cpuinfo').read_text()
    data['model'] = next((x.split(':', 1)[1].strip() for x in cpuinfo.splitlines()
                          if x.startswith('model name')), 'unknown')
    for name in ('perf_event_paranoid', 'kptr_restrict', 'nmi_watchdog'):
        data[name] = Path('/proc/sys/kernel', name).read_text().strip()
    for name in ('scaling_governor', 'scaling_cur_freq', 'scaling_driver'):
        path = Path(f'/sys/devices/system/cpu/cpu{cpu}/cpufreq', name)
        data[name] = path.read_text().strip() if path.exists() else None
    siblings = Path(f'/sys/devices/system/cpu/cpu{cpu}/topology/thread_siblings_list')
    data['thread_siblings'] = siblings.read_text().strip() if siblings.exists() else None
    return data


def read_summary(path):
    metrics = {}
    with path.open(newline='') as stream:
        for row in csv.DictReader(stream):
            key = row.get('Metric Name')
            if key in ('Elapsed Time', 'CPU Time', 'Instructions Retired', 'CPI Rate',
                       'Collector Type', 'Name'):
                metrics[key] = row.get('Metric Value', '')
    if not metrics.get('Collector Type') or not metrics.get('CPU Time'):
        raise ValueError('summary CSV lacks collection metrics; inspect report logs')
    if 'Perf' not in metrics['Collector Type']:
        raise ValueError('expected driverless Perf collection; inspect summary CSV')
    values = [float(metrics['CPU Time']), float(metrics.get('Instructions Retired', 0))]
    if not all(math.isfinite(value) and value > 0 for value in values):
        raise ValueError('no CPU samples/instructions; increase the fixed workload')
    return metrics


def validate_hotspots(path):
    with path.open(newline='') as stream:
        rows = csv.DictReader(stream)
        if not {'Function', 'CPU Time'} <= set(rows.fieldnames or []):
            raise ValueError('hotspots report lacks required columns')
        for row in rows:
            value = float(row['CPU Time'])
            if row['Function'] and math.isfinite(value) and value > 0:
                return
    raise ValueError('no attributed hotspots; inspect process filter and collection logs')


def show(directory, top):
    manifest = json.loads((directory / 'manifest.json').read_text())
    print(f"{manifest['status']}: {directory}")
    if manifest.get('error'):
        print('error: ' + manifest['error'][:240])
    for run in manifest.get('runs', []):
        metrics = run.get('metrics', {})
        print(f"run {run['index']}: " + ', '.join(f'{k}={v}' for k, v in metrics.items()
                                               if k != 'Name'))
        if run.get('warnings'):
            print(f"  warnings saved in run-{run['index']:02d}/collection.stderr")
    if manifest.get('status') != 'complete':
        return 1
    # Display only the first repetition; all repetitions' CSV files remain available.
    with (directory / 'run-01' / 'hotspots.csv').open(newline='') as stream:
        for i, row in enumerate(csv.DictReader(stream)):
            if i >= top:
                break
            print(f"  {row.get('CPU Time', '?')}s {row.get('Function', '?')[:140]}")
    print('Full commands, warnings and reports: manifest.json, run-*/ (no timing claim).')
    return 0
