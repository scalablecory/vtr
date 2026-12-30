#!/usr/bin/env python3
"""Repeatable timer profiles of Windows builds with AMD uProf, from WSL, and their counters.

doctor checks the executable and what uProf supports here. bench fixes the iterations and
requires a filter selecting exactly one vtr benchmark. run accepts an explicit Windows
workload. Both copy the program and its PDB to a folder on a Windows drive, warm up, take
the machine lock, sample the program's time and save the functions it went to. show reads a
bounded view of saved reports. uProf refuses hardware counters while WSL2 is enabled, so
--counters has Windows' own tracing count one more run of the program, through the runner
in tools/perf/counters/ (.claude/skills/profile-uprof/SKILL.md). Only that runner is
elevated: uProf and the program never are.
"""
import argparse
import csv
import json
import math
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import threading
import time

import lock
import vtune
import vtune_support as support
import win_counters

ROOT = Path(__file__).resolve().parents[2]
DEFAULT_UPROF = '/mnt/c/Program Files/AMD/AMDuProf/bin/AMDuProfCLI.exe'
CMD = '/mnt/c/Windows/System32/cmd.exe'
POWERSHELL = '/mnt/c/Windows/System32/WindowsPowerShell/v1.0/powershell.exe'
# Quoted sections of the report: a title alone on a line, then a header, then rows.
FUNCTIONS = 'FUNCTION SUMMARY'
PROCESSES = 'ALL PROCESSES (Sort Event - CPU_TIME)'


def windows_path(path):
    return subprocess.check_output(['wslpath', '-w', str(path)], text=True).strip()


def default_stage():
    """The user's own application data, as WSL sees it."""
    said = subprocess.run([CMD, '/d', '/c', 'echo %LOCALAPPDATA%'], cwd='/mnt/c',
                          capture_output=True, text=True, timeout=20, check=True).stdout
    return Path(subprocess.check_output(['wslpath', '-u', said.strip()],
                                        text=True).strip()) / 'vtr-uprof'


def uprof_path(value):
    return vtune.executable(value or os.environ.get('VTR_UPROF') or DEFAULT_UPROF)


def doctor(args):
    path = uprof_path(args.uprof)
    # Never its --help: from WSL that waits for a key.
    for argv in ([path, '--version'], [path, 'info', '--system']):
        done = subprocess.run(argv, cwd=args.stage or '/mnt/c', stdin=subprocess.DEVNULL,
                              capture_output=True, text=True, timeout=60)
        if done.returncode:
            raise ValueError(' '.join(argv[1:]) + ' failed: ' + done.stdout[-200:])
        for line in done.stdout.splitlines():
            if re.search(r'Version|OS Details|TBP Supported|Hypervisor (Enabled|Vendor)', line):
                print(' '.join(line.split()))
    print('Counters: uProf refuses them while WSL2 is enabled, whatever it lists as supported.')
    print('Counter runner: ' + win_counters.runner_state(args.runner))
    for label, names in win_counters.SETS.items():
        wrong = win_counters.wrong_events(names)
        print(f'--counters {label}: ' + ('not in the registry: ' + ', '.join(wrong) if wrong
                                         else 'ready'))
    return 0


def show(directory, top):
    """The bounded summary, and a table for each set of counters."""
    code = support.show(directory, top)
    manifest = json.loads((directory / 'manifest.json').read_text())
    if code == 0:
        for label in manifest['settings'].get('sets') or {}:
            runs = [dict(run['counters'][label]) for run in manifest['runs']]
            print('\n'.join(win_counters.table(label, runs,
                                               manifest['settings'].get('iterations'))))
    return code


def sections(path):
    """{title: [row, ...]} of the report's tables, each row by its column's name."""
    found, title, header = {}, None, None

    def escaped(line):
        # uProf does not double a quote within a name: x<fixed_string<2>{"id"}>.
        return re.sub(r'^"(.*)"(?=,\d[\d.]*(,|\s*$))',
                      lambda name: '"' + name[1].replace('"', '""') + '"', line)
    with path.open(encoding='utf-8-sig', errors='replace') as stream:
        for row in csv.reader(map(escaped, stream)):
            if not row:
                title = header = None
            elif title is None:
                title, header = (row[0], None) if len(row) == 1 else ('', None)
            elif header is None:
                header = [cell.strip() for cell in row]
                found.setdefault(title, [])
            else:
                found[title].append(dict(zip(header, row)))
    return found


def seconds(row):
    # The heading is `"CPU_TIME" (seconds)`; the csv module leaves its unit on it.
    value = float(next(v for k, v in row.items() if k.startswith('CPU_TIME')))
    if not math.isfinite(value) or value < 0:
        raise ValueError('a time in the report is not one')
    return value


def read_report(path, program, pid=''):
    """The process's time, and [(function, seconds, module)] with the longest first. uProf cuts
    a long path of a program, so `pid` finds one whose number is known."""
    tables = sections(path)
    if PROCESSES not in tables or FUNCTIONS not in tables:
        raise ValueError('no timer samples in the report; inspect the collection log')
    wanted = f' (pid:{pid})' if pid else '\\' + program.lower() + ' (pid:'
    times = [seconds(row) for row in tables[PROCESSES] if wanted in row['PROCESS'].lower()]
    if not times or sum(times) <= 0:
        raise ValueError('no samples of ' + program + '; increase the fixed workload')
    functions = [(row['FUNCTION'], seconds(row), row['MODULE']) for row in tables[FUNCTIONS]]
    own = [name for name, _, module in functions
           if module.lower().endswith('\\' + program.lower())]
    # Without its PDB a function is MODULE!0xADDRESS.
    if not any('!0x' not in name for name in own):
        raise ValueError('no function of ' + program + ' has a name: is its PDB beside it?')
    return sum(times), sorted(functions, key=lambda f: -f[1])


def save_hotspots(path, functions):
    with path.open('w', newline='') as stream:
        out = csv.writer(stream)
        out.writerow(['Function', 'CPU Time', 'Module'])
        out.writerows((name, f'{time:.4f}', module) for name, time, module in functions)


def processor_time(pid):
    """Seconds of a running program of this user in its own code and in the kernel."""
    said = subprocess.run(
        [POWERSHELL, '-NoProfile', '-NonInteractive', '-Command',
         f'$p = Get-Process -Id {int(pid)}; [string]$p.UserProcessorTime.Ticks + " " + '
         '[string]$p.PrivilegedProcessorTime.Ticks'],
        cwd='/mnt/c', stdin=subprocess.DEVNULL, capture_output=True, text=True, timeout=60)
    ticks = re.fullmatch(r'(\d+) (\d+)', said.stdout.strip())  # of 100 ns
    if not ticks:
        raise ValueError(f'no program {pid} runs on Windows, or it is not of this user')
    return tuple(int(each) / 1e7 for each in ticks.groups())


def by_name(functions):
    """The same with one line for all that has no name in a module: uProf gives one for each
    address."""
    found = {}
    for name, time_, module in functions:
        if '!0x' in name:
            name = '[no name in ' + module.rpartition('\\')[2] + ']'
        found[name, module] = found.get((name, module), 0) + time_
    return sorted(((name, time_, module) for (name, module), time_ in found.items()),
                  key=lambda f: -f[1])


def watch(uprof, pid, program, seconds, directory, stage, over=lambda: None):
    """({'seconds': of processor time}, [(function, seconds, module)] with the longest first) of
    a running program, whatever processors it has. `program` is its file's name, `directory` gets
    the report and the raw session, `stage` is a folder on a Windows drive, and `over` is called
    when nothing more is collected.

    uProf's timer sees the program's own code alone, and under a server's load only a part of
    its time (0.8 s of 1.3 s once; why is not known). So the seconds are those that Windows
    keeps, and uProf's samples say how the program's own are shared out."""
    stage = Path(stage) / f'watch-{pid}-{os.getpid()}'
    stage.mkdir(parents=True)
    env, where = environment([]), windows_path(stage) + '\\session'

    def step(name, *argv):
        done = support.execute([uprof, *argv], directory, name, seconds + 120, env, stage)
        if done['returncode']:
            raise ValueError(f'uProf: {name} exited {done["returncode"]}; see {directory}')
    try:
        before, began = processor_time(pid), time.monotonic()
        step('collection', 'collect', '--config', 'tbp', '-p', str(pid), '-d', str(seconds),
             '-o', where)
        over()
        part = seconds / max(time.monotonic() - began, seconds)  # it starts and ends meanwhile
        user, kernel = (part * (now - then) for now, then in zip(processor_time(pid), before))
        step('report', 'report', '-i', where, '--detail', '--cutoff', '1000')
        shutil.copytree(stage / 'session', directory / 'session')
        shutil.copyfile(stage / 'session/report.csv', directory / 'report.csv')
    finally:
        shutil.rmtree(stage, ignore_errors=True)
    total, functions = read_report(directory / 'report.csv', program, pid)
    own = [(name, user * time_ / total, module) for name, time_, module in by_name(functions)]
    return {'seconds': user + kernel, 'seconds that uProf saw': total}, sorted(
        [*own, ('[the kernel]', kernel, '[the kernel]')], key=lambda f: -f[1])


def staged(source, folder):
    """A copy that a Windows program can open by a drive's path, with its PDB if it has one."""
    for path in (source, source.with_suffix('.pdb')):
        if path == source or path.is_file():
            shutil.copyfile(path, folder / path.name)
    copy = folder / source.name
    copy.chmod(0o755)
    return copy


def stop_leftover(program):
    """Killing uProf's WSL side leaves the program it launched running on Windows. Its path
    is this run's own copy, so nothing else can match."""
    where = windows_path(program).replace("'", "''")
    subprocess.run([POWERSHELL, '-NoProfile', '-NonInteractive', '-Command',
                    f"Get-Process | Where-Object Path -eq '{where}' | Stop-Process -Force"],
                   cwd='/mnt/c', stdin=subprocess.DEVNULL, capture_output=True, timeout=60)


def workload(args):
    if args.sub == 'bench':
        if not args.filter.strip() or args.iterations <= 0:
            raise ValueError('bench needs a nonempty filter and positive fixed iterations')
        return Path(args.binary).resolve(strict=True), [
            '--filter', args.filter, '--iterations', str(args.iterations),
            '--cpu', str(args.cpu)]
    cmd = args.command[1:] if args.command[:1] == ['--'] else args.command
    if not cmd:
        raise ValueError('run requires an explicit workload after --')
    return Path(cmd[0]).resolve(strict=True), cmd[1:]


def one_benchmark(args, output, program, options, env):
    probe = [program, *options]
    probe[probe.index('--iterations') + 1] = '0'
    vtune.checked(probe, output, 'selection', args, env)
    text = (output / 'selection.stdout').read_text()
    names = re.findall(r'^\s*(\S.*?)\s{2,}\d+ iters', text, re.M)
    if len(names) != 1:
        raise ValueError(f'filter selected {len(names)} benchmarks; require exactly one')
    return names[0]


def require_result(args, path):
    if args.sub == 'bench' and not re.search(rf'\b{args.iterations} iters',
                                             path.read_text(errors='replace')):
        raise ValueError(f'the benchmark did not finish; see {path.name}')


def counted(args, label, program, options, directory, env, stage):
    """One more run of the program, without uProf, counted by the runner."""
    saved = directory / f'counters-{label}.json'
    with win_counters.recording(args.runner, Path(program).name, args.sets[label],
                                args.timeout + 5, saved):
        vtune.checked([program, *options], directory, f'counted-{label}', args, env)
    require_result(args, directory / f'counted-{label}.stdout')
    # Pairs: the manifest sorts a dictionary's names, and a set has an order.
    return list(win_counters.totals(saved, windows_path(stage)).items())


def perform(args, output, manifest, env, stage):
    program, options = manifest['staged'], manifest['workload'][1:]
    if args.sub == 'bench':
        manifest['benchmark'] = one_benchmark(args, output, program, options, env)
    vtune.checked([program, *options], output, 'warmup', args, env)
    for index in range(1, args.runs + 1):
        directory = output / f'run-{index:02d}'
        directory.mkdir()
        run = {'index': index}
        manifest['runs'].append(run)
        session = stage / directory.name
        where = windows_path(stage) + '\\' + directory.name
        run['collection'] = vtune.checked(
            [manifest['uprof'], 'collect', '--config', 'tbp', '--affinity', str(args.cpu),
             '-o', where, windows_path(program), *options], directory, 'collection', args, env)
        # uProf exits 0 whatever the program did, so a benchmark shows its result line.
        require_result(args, directory / 'collection.stdout')
        vtune.checked([manifest['uprof'], 'report', '-i', where, '--detail', '--cutoff', '1000'],
                      directory, 'report', args, env)
        shutil.copyfile(session / 'report.csv', directory / 'report.csv')
        total, functions = read_report(directory / 'report.csv', Path(program).name)
        save_hotspots(directory / 'hotspots.csv', functions)
        run['metrics'] = {'CPU Time': f'{total:.3f}', 'Collector Type': 'uProf timer, 1 ms'}
        shutil.copytree(session, directory / 'session')
        run['counters'] = {label: counted(args, label, program, options, directory, env, stage)
                           for label in args.sets}
        support.save(output / 'manifest.json', manifest)


def collect(args, output, manifest, env, stage):
    with (output / 'lock.log').open('w') as log:
        with lock.measuring('uprof ' + args.label, args.max_load, args.wait, out=log) as info:
            manifest['lock'] = info
            samples, stop = [], threading.Event()
            thread = threading.Thread(target=vtune.sample_load, args=(stop, samples),
                                      daemon=True)
            thread.start()
            try:
                env['VTR_PERF_LOCK'] = 'held, load %.2f at start' % info['load_start']
                perform(args, output, manifest, env, stage)
            finally:
                stop.set()
                thread.join()
                support.save(output / 'load.json', samples)


def environment(pairs):
    env, names = dict(os.environ), ['VTR_PERF_LOCK']
    for pair in pairs:
        key, sep, value = pair.partition('=')
        if not sep or not re.fullmatch(r'[A-Za-z_][A-Za-z0-9_]*', key):
            raise ValueError('--env requires KEY=VALUE')
        env[key] = value
        names.append(key)
    # Only what WSLENV names reaches a Windows program.
    env['WSLENV'] = ':'.join(filter(None, [env.get('WSLENV'), *names]))
    return env


def capture(args):
    if not re.fullmatch(r'[a-zA-Z0-9][a-zA-Z0-9_.-]{0,63}', args.label):
        raise ValueError('label must be 1..64 letters, digits, dots, underscores or hyphens')
    if not 0 <= args.cpu < 64:
        raise ValueError('CPU must be 0 to 63')
    (source, options), uprof = workload(args), uprof_path(args.uprof)
    if source.suffix.lower() != '.exe':
        raise ValueError('the workload must be a Windows .exe (the windows-clang preset)')
    if any(re.search(r'\s', option) for option in options):
        raise ValueError('uProf splits an argument that has a space: use one without')
    args.sets = {label: win_counters.SETS[label] for label in args.counters}
    if args.counter:
        args.sets[win_counters.CHOSEN] = args.counter
    if args.sets:
        win_counters.require(args.runner, args.timeout + 5, args.sets)
    env = environment(args.env)
    inputs = [Path(p).resolve(strict=True) for p in args.input]
    output = Path(args.output).resolve() / args.label
    output.mkdir(parents=True, exist_ok=False)
    stage = Path(args.stage or default_stage()) / f'{args.label}-{os.getpid()}'
    manifest = {'schema': 1, 'status': 'running', 'workload': [str(source), *options],
                'uprof': uprof, 'runs': [], 'started': time.time(),
                'settings': dict(vars(args), runner=str(args.runner)),
                'environment': dict(pair.split('=', 1) for pair in args.env)}
    try:
        stage.mkdir(parents=True)
        args.cwd = str(stage)
        pdb = source.with_suffix('.pdb')
        manifest['source'] = support.snapshot(
            ROOT, output, source, inputs + [pdb] * pdb.is_file(), Path(args.build_dir).resolve())
        manifest['staged'] = str(staged(source, stage))
        for path in inputs:
            shutil.copyfile(path, stage / path.name)
        if support.digest(manifest['staged']) != manifest['source']['files'][str(source)]:
            raise ValueError('the program changed while it was copied')
        vtune.checked([uprof, '--version'], output, 'version', args, env)
        support.save(output / 'manifest.json', manifest)
        collect(args, output, manifest, env, stage)
        manifest['status'] = 'complete'
    except (Exception, KeyboardInterrupt) as error:
        manifest['status'] = 'refused' if isinstance(error, lock.Busy) else 'failed'
        manifest['error'] = f'{type(error).__name__}: {error}'
        if manifest['runs']:
            stop_leftover(manifest['staged'])
    finally:
        manifest['finished'] = time.time()
        support.save(output / 'manifest.json', manifest)
        shutil.rmtree(stage, ignore_errors=True)
    show(output, 5)
    return {'complete': 0, 'refused': 75}.get(manifest['status'], 1)


def parser():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('--uprof', help='AMDuProfCLI.exe, as WSL sees it (or VTR_UPROF)')
    ap.add_argument('--stage', help='folder on a Windows drive (default: LOCALAPPDATA)')
    ap.add_argument('--runner', type=Path, default=win_counters.RUNNER,
                    help='folder of the installed counter runner')
    sub = ap.add_subparsers(dest='sub', required=True)
    sub.add_parser('doctor')
    for name in ('run', 'bench'):
        p = sub.add_parser(name)
        p.add_argument('label')
        p.add_argument('--cpu', type=int, required=True)
        p.add_argument('--output', default=str(ROOT / 'build/uprof'))
        p.add_argument('--build-dir', default=str(ROOT / 'build/windows-clang'))
        p.add_argument('--input', action='append', default=[],
                       help='hash an input file and copy it beside the program')
        p.add_argument('--env', action='append', default=[], help='record and set KEY=VALUE')
        p.add_argument('--runs', type=vtune.count, default=3)
        p.add_argument('--counters', action='append', default=[], metavar='SET',
                       choices=list(win_counters.SETS),
                       help='count a set, in a run of its own: ' + ', '.join(win_counters.SETS))
        p.add_argument('--counter', action='append', metavar='NAME',
                       help='count this in one more run, up to six (wpr.exe -pmcsources)')
        p.add_argument('--timeout', type=vtune.positive, default=120,
                       help='seconds per subprocess')
        p.add_argument('--max-load', type=vtune.positive, default=1.0)
        p.add_argument('--wait', type=vtune.positive, default=30)
        if name == 'bench':
            p.add_argument('--binary', required=True)
            p.add_argument('--filter', required=True)
            p.add_argument('--iterations', type=int, required=True)
    show = sub.add_parser('show')
    show.add_argument('directory', type=Path)
    show.add_argument('--top', type=vtune.count, default=10)
    return ap


def main(argv=None):
    argv = list(sys.argv[1:] if argv is None else argv)
    split = argv.index('--') if '--' in argv else len(argv)
    args = parser().parse_args(argv[:split])
    args.command = argv[split + 1:]
    try:
        if args.sub == 'doctor':
            return doctor(args)
        if args.sub == 'show':
            return show(args.directory, args.top)
        return capture(args)
    except (OSError, ValueError, subprocess.SubprocessError) as error:
        print(f'uprof: {error}', file=sys.stderr)
        return 1


if __name__ == '__main__':
    sys.exit(main())
