#!/usr/bin/env python3
"""What vtr's shop as a machine on Hyper-V does for one request, on 4 and on 8 processors, by its
own counts and by the hypervisor's (decision 0292): is it more work, or the same work that takes
longer?

  count_runs.py FOLDER          # 35 rows by HTTPS and h2c, 4 and 8 processors: some 5 minutes
  count_runs.py FOLDER --json   # `json` instead, where the load tool is full before 50 % of 8
  count_runs.py FOLDER --500    # answers of 500 rows, some 12 frames each
  count_runs.py FOLDER --read   # the tables again, of a folder that is there

Build first: tools/check.py build -p windows-clang load
             tools/check.py build -p kvm-x86_64 shop_hyperv
FOLDER is new, and gets suite_check.py's folders `four` and `eight`. The counts need no quiet
computer. The times beside them do.

The machine counts its loop's passes and sleeps, interrupts and frames. The signals to the host are
hypercalls, which the hypervisor counts itself, for each virtual processor. Windows' typeperf reads
that once a second, as soon as the machine runs, with the frames that its adapter sent and received
in the same second; it changes nothing. Its lines stand below the table, by how busy the machine
was in that second: a measured second begins between two of them, so no line is one measurement.
The files of typeperf name this computer: they are not for the repository.

It ends with 0 when both machines ran and were counted; with 1 when a cell of suite_check.py had a
fault or the hypervisor's counts are missing, beside the tables of what is there; and with 2, and
no table, when suite_check.py did not run at all or nothing has a result.
"""
import argparse
import csv
import datetime
import glob
import json
import os
import statistics
import subprocess
import sys
import threading

HERE = os.path.dirname(os.path.abspath(__file__))
TYPEPERF = '/mnt/c/Windows/System32/typeperf.exe'
MACHINE = 'vtr-test'  # on_hyperv.py starts the shop as this one
PROCESSOR = r'\Hyper-V Hypervisor Virtual Processor(%s*)' % MACHINE + '\\'
ADAPTER = r'\Hyper-V Virtual Network Adapter(*)' + '\\'
NOT_OURS = 'Default Switch', '(WSL'  # adapters of Windows' own, which carry the same frames
CALLS, BUSY = 'Hypercalls/sec', '% Guest Run Time'
BY_HOST = (CALLS, 'Synthetic Interrupt Hypercalls/sec', 'Virtual Interrupts/sec',
           'Total Intercepts/sec', BUSY, '% Hypervisor Run Time')
# What makes the guest stop, each with a counter of its time.
ACTS = {'HLT Instructions': 'hlt', 'MSR Accesses': 'registers', 'Hypercalls': 'hypercalls',
        'External Interrupts': 'external', 'Pending Interrupts': 'window',
        'CPUID Instructions': 'cpuid', 'IO Instructions': 'ports',
        'Emulated Instructions': 'emulated', 'Nested Page Fault Intercepts': 'page faults',
        'Page Invalidations': 'invlpg', 'Control Register Accesses': 'cr',
        'Debug Register Accesses': 'dr', 'MWAIT Instructions': 'mwait',
        'Other Intercepts': 'other', 'Total Intercepts': 'all'}
MORE = {'APIC EOI Accesses/sec': 'eoi', 'APIC MMIO Accesses/sec': 'apic by memory',
        'APIC Self IPIs Sent/sec': 'self ipi', 'APIC IPIs Sent/sec': 'ipi',
        'Synthetic Interrupts/sec': 'synthetic', 'Virtual Interrupts/sec': 'virtual',
        'Hardware Interrupts/sec': 'hardware', 'Posted Interrupt Notifications/sec': 'posted',
        'Logical Processor Dispatches/sec': 'dispatches',
        'Logical Processor Migrations/sec': 'migrations'}
ASKED = list(dict.fromkeys([*BY_HOST, *(act + '/sec' for act in ACTS), *MORE,
                            *(act + ' Cost' for act in ACTS)]))
FRAMES = 'Packets Sent/sec', 'Packets Received/sec'
CHUNK = 15  # typeperf ends by itself after so many seconds, also when this program was killed
ENOUGH = 1000  # frames a second; below, a count for each says nothing
WAYS = 'https', 'h2c'
SHARES = 25, 50, 75
PROCESSORS = {'four': 4, 'eight': 8}  # the row shares-NAME, in the folder NAME
NAMES = {'passes': 'passes', 'sleeps': 'sleeps', 'interrupts': 'interrupts',
         'frames_received': 'frames in', 'frames_sent': 'frames out'}
COLUMNS = [*NAMES, 'between cores', 'us', 'fullest', 'by time']


class Nothing(Exception):
    """There is no result to tell."""


# -- the run

def watch(folder, ended):
    """Until `ended`: asks each second whether the machine's processors have counters, and while
    they do, writes files of CHUNK seconds."""
    asked = 0
    while not ended.is_set():
        there = subprocess.run([TYPEPERF, PROCESSOR + CALLS, '-si', '1', '-sc', '1'], check=False,
                               stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                               stderr=subprocess.DEVNULL).returncode == 0
        if not there:
            ended.wait(1)
            continue
        with open('%s/host-%03d.csv' % (folder, asked), 'wb') as out:
            subprocess.run([TYPEPERF, *(PROCESSOR + each for each in ASKED),
                            *(ADAPTER + each for each in FRAMES), '-si', '1', '-sc', str(CHUNK)],
                           stdout=out, stderr=subprocess.STDOUT, stdin=subprocess.DEVNULL,
                           check=False)
        asked += 1


def run(folder, name, more):
    """The exit status of suite_check.py for one machine, counted meanwhile."""
    folder = os.path.join(folder, name)
    os.makedirs(folder)
    ended = threading.Event()
    host = threading.Thread(target=watch, args=(folder, ended))
    host.start()
    try:
        return subprocess.run(
            ['taskset', '-c', '0-31', sys.executable, os.path.join(HERE, 'suite_check.py'),
             folder + '/suite', '--hyperv', '--databases', 'vtr-databases', '--tool-threads', '6',
             '--rows', 'shares-' + name, '--ways', ','.join(WAYS), *more],
            check=False).returncode
    finally:
        ended.set()
        host.join()


def run_both(folder, more):
    """The worse exit status of the two. Raises Nothing when suite_check.py did not try a cell."""
    worst = 0
    for name in PROCESSORS:
        status = run(folder, name, more)
        if status not in (0, 1):  # 1 is a fault in a cell, and the others count
            raise Nothing('suite_check.py did not run shares-%s (exit status %d)' % (name, status))
        worst = max(worst, status)
    return worst


# -- what the machine counted

def result_of(folder, name, way):
    """suite_check.py's file of these shares, or None."""
    found = glob.glob('%s/%s/suite/*hyperv-shares-%s-%s.json' % (
        glob.escape(folder), name, name, way))
    return found[0] if found else None


def of_a_request(its, seconds):
    """What the machine did for one, by name: the counts are of `did['seconds']`, and the requests
    of the measured time."""
    did = its['server_did']
    requests = its['done_in_time'] / seconds * did['seconds']
    out = {name: sum(core[name] for core in did['cores']) / requests for name in NAMES}
    out['between cores'] = did['frames_between_cores'] / requests
    out['us'] = 1e6 * sum(its['server_cores']) * seconds / its['done_in_time']
    many = [core['connections'] for core in did['cores']]
    out['fullest'] = max(many) * len(many) / sum(many)
    out['by time'] = max(its['server_cores']) * len(many) / sum(its['server_cores'])
    return out


def cells(folder, name, way):
    """{share: what it did for a request, or why nobody knows}."""
    path = result_of(folder, name, way)
    if not path:
        return dict.fromkeys(SHARES, 'was not run')
    out = dict.fromkeys(SHARES, 'has no result')
    with open(path, encoding='utf-8') as file:
        for load in json.load(file)['loads']:
            asked = load['asked']
            if load['runs'] and load['runs'][0].get('server_did'):
                out[asked['server_cpu']] = of_a_request(load['runs'][0], asked['seconds'])
            elif load.get('missing'):
                out[asked['server_cpu']] = 'has no result: ' + load['missing']
    return out


def tell_requests(folder, out=print):
    """Prints the table. Raises Nothing when no machine has a number."""
    found = {(name, way): cells(folder, name, way) for name in PROCESSORS for way in WAYS}
    if not any(isinstance(each, dict) for its in found.values() for each in its.values()):
        raise Nothing('no share in %s has a result' % folder)
    out('FOR ONE REQUEST (fullest: the connections of the fullest core over the mean)')
    out('%-6s %-5s %-9s' % ('way', 'share', 'machine') + ''.join(
        '%14s' % NAMES.get(each, each) for each in COLUMNS))
    for way in WAYS:
        for share in SHARES:
            four, eight = (found[name, way][share] for name in PROCESSORS)
            for many, its in ((4, four), (8, eight)):
                out('%-6s %-5d %-9d' % (way, share, many) + (
                    ' ' + its if isinstance(its, str) else
                    ''.join('%14.3f' % its[each] for each in COLUMNS)))
            if isinstance(four, dict) and isinstance(eight, dict):
                out('%-6s %-5d %-9s' % (way, share, '8 over 4') + ''.join(
                    '%14s' % ('x%.2f' % (eight[each] / four[each]) if four[each] else '-')
                    for each in COLUMNS))


# -- what the hypervisor counted

def frames_in(head, row, name):
    """Of the machine's own adapter. Windows gives some another name: then the busiest."""
    ours = [(MACHINE + '_' in head[i], float(row[i] or 0)) for i in range(1, len(row))
            if head[i].endswith('\\' + name) and not any(each in head[i] for each in NOT_OURS)]
    return max(ours, default=(False, 0.0))[1]


def second_of(head, row):
    """What typeperf said of one second: the sums over the machine's processors, the cost of an act
    as the mean of all, and its adapter's frames. ValueError for a line that is not whole."""
    if len(row) != len(head):
        raise ValueError(row)
    own = [name.rsplit('\\', 1)[-1] for name in head]

    def values(name):
        return [float(row[i]) for i, each in enumerate(own) if each == name]
    one = {each: sum(values(each)) for each in ASKED}
    for act in ACTS:  # its cost is a mean for each processor: weighed by how many it had
        many, dear = values(act + '/sec'), values(act + ' Cost')
        if sum(many) and len(many) == len(dear):
            one[act + ' Cost'] = sum(m * d for m, d in zip(many, dear, strict=True)) / sum(many)
    one['at'] = datetime.datetime.strptime(row[0], '%m/%d/%Y %H:%M:%S.%f').timestamp()
    one['busy'] = one[BUSY] / len(values(BUSY))
    return one | {each: frames_in(head, row, each) for each in FRAMES}


def seconds_of(folder, name):
    """second_of() of each whole line that typeperf wrote."""
    out = []
    for path in sorted(glob.glob('%s/%s/host-*.csv' % (glob.escape(folder), name))):
        with open(path, encoding='utf-8', errors='replace', newline='') as file:
            rows = [row for row in csv.reader(file) if len(row) > 2]
        for row in rows[1:]:
            try:
                out.append(second_of(rows[0], row))
            except (ValueError, ZeroDivisionError):  # the machine went away, or the line is cut
                continue
    return out


def by_busy(said, path):
    """[(class, seconds)] of those that lie in the run whose result is `path`, by how busy the
    machine's processors were."""
    with open(path, encoding='utf-8') as file:
        began = datetime.datetime.fromisoformat(
            json.load(file)['began'].replace('Z', '+00:00')).timestamp()
    here = [one for one in said if began <= one['at'] <= os.path.getmtime(path)]
    classes = [('%d-%d %%' % (low, low + 15),
                [one for one in here if low <= one['busy'] < low + 15])
               for low in range(10, 100, 15)]
    return [(name, some) for name, some in classes if some]


def tell_host(folder, name, out=print):
    """Prints what the hypervisor counted, by how busy the processors were: a second's medians, and
    then what stopped the machine. False, when it has nothing."""
    said = seconds_of(folder, name)
    ways = {way: by_busy(said, path) for way in WAYS if (path := result_of(folder, name, way))}
    out('\n%d processors, counted by the hypervisor in %d seconds:' % (PROCESSORS[name], len(said)))
    if not any(ways.values()):
        out('no such second lies in a run: nothing is known of hypercalls and intercepts')
        return False
    out('%-6s %-9s %7s' % ('way', 'busy', 'seconds') + ''.join('%12s' % each for each in (
        'hypercalls', 'of SynIC', 'interrupts', 'intercepts', 'frames out', 'frames in',
        'hypervisor', 'hypercalls')))
    out('%-6s %-9s %7s' % ('', '', '') + '%12s' * 8 % ('', '', '', '', '', '', '% of one',
                                                       'a frame'))
    for way, classes in ways.items():
        for busy, some in classes:
            sent = [one[CALLS] / one[FRAMES[0]] for one in some if one[FRAMES[0]] > ENOUGH]
            out('%-6s %-9s %7d' % (way, busy, len(some)) + ''.join(
                '%12s' % format(statistics.median(one[each] for one in some), ',.0f')
                for each in (*BY_HOST[:4], *FRAMES, BY_HOST[5]))
                + '%12s' % ('%.3f' % statistics.median(sent) if sent else '-'))
    out('\nwhat stopped it, for a frame sent; in brackets what one took, in nanoseconds:')
    for way, classes in ways.items():
        for busy, some in classes:
            if some := [one for one in some if one[FRAMES[0]] > ENOUGH]:
                tell_acts('%s, %s, %d seconds:' % (way, busy, len(some)), some, out)
    return True


def tell_acts(title, some, out):
    def a_frame(each):
        return statistics.median(one[each] / one[FRAMES[0]] for one in some)
    out(title)
    out('    ' + ', '.join('%s %.3f [%.0f]' % (
        short, a_frame(act + '/sec'), statistics.median(one[act + ' Cost'] for one in some))
        for act, short in ACTS.items() if a_frame(act + '/sec') >= 0.0005))
    out('    ' + ', '.join('%s %.3f' % (short, a_frame(each)) for each, short in MORE.items()))


HOW_TO_READ = """
us over 1 and all counts near 1: the same work takes longer. That is the hardware, the hypervisor,
or a line of memory that several of our cores write: these counts do not tell which.
A count that grows as us does names the work to look at."""


def main(words=None):
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('folder', metavar='FOLDER')
    what = parser.add_mutually_exclusive_group()
    what.add_argument('--json', action='store_const', dest='more', const=['--scenario', 'json'])
    what.add_argument('--500', action='store_const', dest='more', const=['--count', '500'])
    what.add_argument('--read', action='store_true')
    said = parser.parse_args(words)
    folder = os.path.abspath(said.folder)
    try:
        if not said.read and os.path.exists(folder):
            raise Nothing('%s is there already: --read tells it again' % folder)
        status = 0 if said.read else run_both(folder, said.more or [])
        tell_requests(folder)
    except Nothing as why:
        print('count_runs:', why, file=sys.stderr)
        return 2
    counted = [tell_host(folder, name) for name in PROCESSORS]
    print(HOW_TO_READ)
    if status:
        print('suite_check.py found a fault: see %s/*/suite/page.txt' % folder)
    return status or (0 if all(counted) else 1)


if __name__ == '__main__':
    sys.exit(main())
