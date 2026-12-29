#!/usr/bin/env python3
"""Looks for the settings with which each server of the suite is fastest: above all, how many
connections to PostgreSQL it should have. suite.py --settings FOLDER/settings.json measures with
them.

  connections.py FOLDER [--division 1/2/4] [--servers vtr,tokio,aspnet] [--rounds 2]

Each server gets each of its settings below in turn, with a fresh start and fresh databases, and the
usual load without a rate (`browse`, HTTP/1.1, 64 connections) for a few seconds. The next round
goes the other way through the list, so that a computer that becomes slower favors none. The
setting with the most requests a second, over all rounds, is the server's. What is only for some
servers is tried last, with that one: Tokio on one thread when it has one processor, and .NET's
collector with all its heaps when it has more. That is taken when its slowest round is faster than
the fastest without it.

The same command goes on in a folder that was begun. Keep the computer quiet, as for suite.py.
It ends with 0 when each server has its settings, and with 1 when one has none.
"""
import contextlib
import os
import statistics
import sys

import suite  # first: it says where lock is
import database
import lock
import readable

WARM_UP, SECONDS = 15, 6
START = 9  # seconds for the start and end of a server and its databases, about


def most(connections, lent=None):
    return ('--connections', str(connections), *(('--lent', str(lent)) if lent else ()))


# At most 100 (contract.md). Npgsql gives a connection to one statement at a time, so few make the
# 64 requests wait. Tokio's server has some of its connections for who writes.
SETTINGS = {'vtr': [most(n) for n in (4, 8, 16, 32, 100)],
            'tokio': [most(n, n // part) for n in (4, 8, 16, 32, 100) for part in (4, 2)],
            'aspnet': [most(n) for n in (8, 16, 32, 64, 100)]}


def tried_last(name, processors):
    """More arguments, more for the environment."""
    if name == 'tokio' and processors == 1:
        return ('--current-thread',), {}
    if name == 'aspnet' and processors > 1:
        return (), {'DOTNET_GCDynamicAdaptationMode': '0'}
    return None


def best(rates):
    """{setting: its rate in each round} -> the setting."""
    return max(rates, key=lambda setting: statistics.mean(rates[setting]))


def is_better(more, plain):
    return min(more) > max(plain)


class Sweep:
    """`base` is a suite.Suite: its folder, division, programs and load tool."""

    def __init__(self, base, rounds):
        self.base, self.rounds, self.names = base, rounds, base.servers

    def minutes(self):
        """What is left, about."""
        runs = sum(len(SETTINGS[name]) + bool(tried_last(name, len(self.base.division.server)))
                   for name in self.names) * self.rounds
        return runs * (START + WARM_UP + SECONDS + 2) / 60

    def rate(self, name, arguments, environment, turn):
        """Requests a second. A result that is there is not measured again."""
        words = [*arguments, *('%s=%s' % one for one in environment.items())]
        file = self.base.path('%s %s, round %d' % (name, ' '.join(words), turn + 1))
        if not os.path.exists(file + '.json'):
            self.base.given[name] = {'arguments': list(arguments), 'environment': environment}
            with (self.base.running(name) as shop,
                  open(file + '.txt', 'w', encoding='utf-8') as said):
                self.base.ask(name, shop, 'http1', said, '--warm-up', str(WARM_UP), '--seconds',
                              str(SECONDS), '--result', file + '.json')
        if not os.path.exists(file + '.json'):
            raise suite.Cannot('%s with %s: there was no result: %s' % (
                name, ' '.join(words), suite.last_line(file + '.txt')))
        result = readable.read(file + '.json')
        if why := suite.load_failed(result):
            raise suite.Cannot('%s with %s: %s' % (name, ' '.join(words), why))
        (run,) = result['loads'][0]['runs']
        found = run['done_in_time'] / result['loads'][0]['asked']['seconds']
        print('%-7s %-70s %9.0f' % (name, ' '.join(words), found), flush=True)
        return found

    def rates(self, name, settings):
        """`settings` are pairs of arguments and environment; a list of rates for each."""
        found = [[] for _ in settings]
        for turn in range(self.rounds):
            order = list(range(len(settings)))
            for i in reversed(order) if turn % 2 else order:
                found[i].append(self.rate(name, *settings[i], turn))
        return found

    def of(self, name):
        """The server's arguments and environment."""
        rates = self.rates(name, [(each, {}) for each in SETTINGS[name]])
        rates = dict(zip(SETTINGS[name], rates, strict=True))
        arguments = best(rates)
        if last := tried_last(name, len(self.base.division.server)):
            (more,) = self.rates(name, [((*arguments, *last[0]), last[1])])
            if is_better(more, rates[arguments]):
                return {'arguments': [*arguments, *last[0]], 'environment': last[1]}
        return {'arguments': list(arguments), 'environment': {}}

    def run(self):
        self.base.look()
        os.makedirs(self.base.folder, exist_ok=True)
        measure = {'programs': {name: suite.digest(self.base.programs[name])
                                for name in self.names},
                   'load tool': suite.digest(self.base.load), 'seconds': [WARM_UP, SECONDS],
                   'division': [self.base.division.server, self.base.division.tool,
                                self.base.division.databases]}
        kept = suite.read_json(self.base.path('sweep.json'))
        if kept not in (None, measure):
            raise suite.Cannot('%s was begun with other programs or another division: take a new '
                               'folder' % self.base.folder)
        suite.keep_json(self.base.path('sweep.json'), measure)
        print(self.base.division.text())
        print('about %.0f minutes when nothing is there yet; requests a second:' % self.minutes(),
              flush=True)
        chosen, failed = {}, False
        with (lock.measuring('the settings of the servers', max_load=2.0, wait=suite.PATIENCE)
              if self.rounds > 1 else contextlib.nullcontext()):  # one round only tries it
            if busy := suite.wait_for_quiet():
                print('NOT QUIET:', busy)
            for name in self.names:
                try:
                    chosen[name] = self.of(name)
                except (suite.Cannot, database.Missing, readable.Unreadable) as why:
                    print('%s has no settings: %s' % (name, why), flush=True)
                    failed = True
        suite.keep_json(self.base.path('settings.json'), chosen)
        for name, its in chosen.items():
            print('%-7s is fastest with %s' % (name, ' '.join(
                [*its['arguments'], *('%s=%s' % one for one in its['environment'].items())])))
        return not failed


def asked_for(words):
    parser = suite.options_of(__doc__)
    parser.add_argument('--rounds', type=int, default=2)
    said = parser.parse_args(words)
    if said.rounds < 1:
        raise suite.Cannot('--rounds takes 1 or more')
    if said.settings:
        raise suite.Cannot('--settings is what this program looks for')
    return Sweep(suite.Suite(ways=['http1'], starts=1, **suite.made_of(said)), said.rounds)


if __name__ == '__main__':
    sys.exit(suite.main(asked_for))
