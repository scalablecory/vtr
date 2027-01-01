#!/usr/bin/env python3
"""Runs a program on a network whose cable is pulled and put back, and prints what it and the
network's server said as one list by time:

    tools/netns/cable_trial.py './dhcp_watch' --cable '3:off 14:on' [--server OPTIONS]
        [--address 10.0.0.1/24] [--after 15] [--good REGEX] [--logs DIR]
    tools/netns/cable_trial.py './dhcp_watch' --cable 3:off --outage 1 20 1 --good REGEX [-j 4] ...

PROGRAM, a shell command that prints each line at once, uses the TAP device `tap0`, whose other
end is Linux with --address and dnsmasq with the options --server (default: `-F
10.0.0.50,10.0.0.99`, a DHCP server; '' starts none). The times are seconds after the program's
start. A trial ends --after seconds after the last change of the cable. All of it is in
namespaces of its own (sweep.py), and needs no rights.

--outage FROM TO STEP makes a trial of each length, in seconds, in which the cable comes back
after the last `off`: some faults show in a few lengths alone. It says for each how long after
the cable was back the first line of the program that REGEX finds came, or that none did. A program
that prints a line only when something changed prints none when it has all as before: pull the
cable before its first such line, or read in the list what the network's server was asked.

--after must be longer than the longest pause of the program. A DHCP client that is not told of the
cable asks again after 4, 8, 16, 32 and then each 64 s, a second more or less (RFC 2131, 4.1): 70.

--logs keeps each list, as 11.log for an outage of 11 s and cable.log without --outage.

Exit: 0 with --good, such a line came after the last change of the cable in every trial; without,
the trial ran; 1 it did not come; 2 a program failed or nothing ran, or a usage error.

Tests: tools/tests/test_cable_trial.py; mutations: tools/tests/cable_trial_mutations.json."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import os
import re
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import sweep  # noqa: E402  a trial of two commands in namespaces of its own

HEAD_START = 1  # seconds, in which the server begins to listen
SAID = re.compile(r' *(\d+) ([AB]) (.*)')  # a line of sweep.py's log
NAMES = {'A': 'network', 'B': 'program'}
UNCHANGED = 'the cable did not change'


def cable(text):
    """[(seconds, 'on' or 'off')] of '3:off 14:on'."""
    changes = []
    for word in text.split():
        m = re.fullmatch(r'(\d+(?:\.\d+)?):(on|off)', word)
        if not m or changes and float(m[1]) <= changes[-1][0]:
            raise argparse.ArgumentTypeError('%r: such as 3:off 14:on, each later than the one '
                                             'before' % word)
        changes.append((float(m[1]), m[2]))
    if not changes:
        raise argparse.ArgumentTypeError('no change of the cable')
    return changes


def network(changes, server):
    """The shell command that is the program's network: the server, and the cable's changes."""
    lines, now = [], -HEAD_START
    if server:
        lines.append('{ dnsmasq -d -C /dev/null -hR5 --leasefile-ro -i tap0 %s 2>&1; '
                     'echo "the server ended with $?"; } &' % server)
    for at, how in changes:
        # Told before it is done: a quick program answers before a busy `ip` has returned.
        lines.append('sleep %g; echo "the cable is %s"; '
                     'ip link set tap0 carrier %s || echo "%s"' % (
            at - now, {'on': 'in', 'off': 'out'}[how], how, UNCHANGED))
        now = at
    return '\n'.join(lines + ['wait'])


def trial(program, changes, args, log):
    """(why it broke off or None, [(seconds, who, line)], how long after the last change of the
    cable the program said what --good finds, or None); the list is in the file `log`."""
    why, _ = sweep.trial({
        'a': network(changes, args.server), 'b': program, 'later': HEAD_START, 'bad': None,
        'good': None, 'seconds': changes[-1][0] + args.after,
        'setup': 'ip tuntap add dev tap0 mode tap; ip address add %s dev tap0; '
                 'ip link set tap0 up' % args.address}, log)
    with open(log, encoding='utf-8') as f:
        lines = filter(None, map(SAID.fullmatch, f.read().splitlines()))
    said = [(int(m[1]) / 1000 - HEAD_START, NAMES[m[2]], m[3]) for m in lines]
    with open(log, 'w', encoding='utf-8') as f:
        f.writelines('%8.2f %s  %s\n' % line for line in said)
    changed = [at for at, who, line in said
               if who == 'network' and line.startswith('the cable is')]
    if why == 'passed' and (len(changed) < len(changes) or
                            any(who == 'network' and line == UNCHANGED for _, who, line in said)):
        why = UNCHANGED
    good = None
    if args.good and changed:
        good = next((at - changed[-1] for at, who, line in said if who == 'program' and
                     at >= changed[-1] and args.good.search(line)), None)
    why = re.sub('^([AB]) ended', lambda m: 'the %s ended' % NAMES[m[1]], why)
    return None if why == 'passed' else why, said, good


def nothing(said, args):
    """What is said of a trial in which --good found no line after the cable's last change."""
    before = [at for at, who, line in said if who == 'program' and args.good and
              args.good.search(line)]
    return 'no such line in %g s: %s' % (
        args.after, 'the last came at %.2f s, before that change, and a program that tells only '
        'what is new has nothing to say; see what the network says' % before[-1] if before else
        'a longer --after may show it')


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('program')
    ap.add_argument('--cable', type=cable, required=True)
    ap.add_argument('--server', default='-F 10.0.0.50,10.0.0.99', metavar='OPTIONS')
    ap.add_argument('--address', default='10.0.0.1/24')
    ap.add_argument('--after', type=float, default=15, metavar='SECONDS')
    ap.add_argument('--good', type=re.compile, metavar='REGEX')
    ap.add_argument('--outage', nargs=3, type=float, metavar=('FROM', 'TO', 'STEP'))
    ap.add_argument('-j', '--jobs', type=int, default=4)
    ap.add_argument('--logs', metavar='DIR')
    args = ap.parse_args(argv)
    lengths = [None]
    if args.outage:
        first, last, step = args.outage
        if step <= 0 or not 0 < first <= last or args.jobs < 1:
            ap.error('--outage FROM TO STEP goes up from over 0 in steps over 0')
        if args.cable[-1][1] != 'off' or not args.good:
            ap.error('--outage needs --cable to end with `off`, and --good')
        lengths = sweep.times(*args.outage)
    logs = args.logs or tempfile.mkdtemp(prefix='cable-trial-')
    os.makedirs(logs, exist_ok=True)

    def run(length):
        back = [(args.cable[-1][0] + length, 'on')] if length else []
        return trial(args.program, args.cable + back, args,
                     os.path.join(logs, '%s.log' % ('%g' % length if length else 'cable')))

    failed = broken = 0
    with ThreadPoolExecutor(args.jobs) as pool:
        for length, (why, said, good) in zip(lengths, pool.map(run, lengths)):
            if length is None:
                print('\n'.join('%8.2f %s  %s' % line for line in said))
            came = why or (nothing(said, args) if good is None else
                           '%.2f s after the cable changed' % good)
            broken += bool(why)
            failed += bool(args.good and not why and good is None)
            if why or args.good:
                print('%s%s' % ('' if length is None else 'out for %g s: ' % length, came),
                      flush=True)
    if args.outage:
        print('cable_trial: %d of %d lengths without that line%s; each list is in %s' % (
            failed, len(lengths), ', %d broke off' % broken if broken else '', logs))
    elif not args.logs:
        os.remove(os.path.join(logs, 'cable.log'))
        os.rmdir(logs)
    return 2 if broken else 1 if failed else 0


if __name__ == '__main__':
    sys.exit(main())
