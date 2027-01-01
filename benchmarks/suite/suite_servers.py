"""The servers that the suite compares: what each can be asked, and the settings it starts with."""
import dataclasses

import on_hyperv
import programs as programs_of
import suite_page
from suite_notes import Cannot, read_json

PLAIN = {'arguments': ['--connections', '20'], 'environment': {}}  # as conformance.Shop starts one


class Server:
    """`speaks` has the ways of asking.WAYS, `lacks` the scenarios whose call it has not got yet,
    and `ours` that vtr's own build makes it. `most` has the processors that a way takes, {way:
    processors}: on more the server starts without it. `machine` makes the start of a server that
    is a machine of its own (on_hyperv.py), and `waits` has why it is not asked a way that it does
    speak. The programs are in programs.py."""

    def __init__(self, speaks, lacks=(), ours=False, most=(), machine=None, waits=()):
        self.speaks, self.lacks, self.ours, self.most = speaks, lacks, ours, dict(most)
        self.machine, self.waits = machine, dict(waits)

    def speaks_on(self, processors):
        return tuple(way for way in self.speaks
                     if way not in self.most or processors <= self.most[way])


SERVERS = {
    'vtr': Server(tuple(suite_page.WAYS), ours=True),
    'tokio': Server(tuple(suite_page.WAYS)),
    'aspnet': Server(tuple(suite_page.WAYS)),
}
MACHINES = ('hyperv', 'machine')  # those that take_machine() adds


def not_there(name, row, way, processors):
    """Why the server, on so many processors, cannot be asked for a row this way; empty: it can."""
    its, title, spoken = SERVERS[name], suite_page.TITLES[name], suite_page.WAYS[way]
    if way in its.waits:
        return its.waits[way]
    if way not in its.speaks:
        return "%s's shop does not speak %s yet" % (title, spoken)
    if way not in its.speaks_on(processors):
        return "%s's shop speaks %s on %d processor%s at most so far, and has %d here" % (
            title, spoken, its.most[way], 's' * (its.most[way] > 1), processors)
    if row.scenario in its.lacks:
        return "%s's shop has no /%s yet" % (title, row.scenario)
    return ''


def take_machine(command=None):
    """vtr's shop as a machine of its own is a server too, by its name, which this returns: on
    Hyper-V, or `command` in WSL starts it, for a trial of all but Hyper-V."""
    name = MACHINES[1 if command else 0]
    SERVERS[name] = Server(
        SERVERS['vtr'].speaks, ours=True,
        waits={'h3': 'Windows reaches a machine in WSL by TCP alone'} if command else {},
        machine=lambda: on_hyperv.Here(command) if command else on_hyperv.HyperV(on_hyperv.IMAGE))
    return name


def program_of(name, scenario, windows):
    """What serves a scenario (programs.py). A machine has one image for all."""
    if not SERVERS[name].machine:
        return programs_of.of_row(name, scenario, windows=windows)
    return dataclasses.replace(programs_of.of_row('vtr', scenario), name=name,
                               program=on_hyperv.IMAGE)


def settings_in(name, division, servers):
    """What the file of --settings, as connections.py writes it, has: by a program's name in
    programs.py {'arguments': [text], 'environment': {name: text}, 'note': text for the page or ''}.
    The best settings depend on the division, so the file has its own."""
    given = read_json(name)
    if given is None:
        raise Cannot('--settings: there is no file %s' % name)

    def texts(them):
        return all(isinstance(each, str) for each in them)

    def right(its):
        return (isinstance(its, dict) and set(its) == {*PLAIN, 'note'}
                and isinstance(its['note'], str)
                and isinstance(its['arguments'], list) and texts(its['arguments'])
                and isinstance(its['environment'], dict) and texts(its['environment'].values()))
    if (not isinstance(given, dict) or set(given) != {'division', 'servers'}
            or not isinstance(given['servers'], dict)
            or not all(program in (*SERVERS, *programs_of.LOOKED_FOR) and right(its)
                       for program, its in given['servers'].items())):
        raise Cannot('%s is not a file of connections.py: it has "division", three lists of '
                     'processors, and "servers", where each of %s has "arguments", "environment" '
                     'and "note"' % (name, ', '.join(SERVERS)))
    ours = [division.server, division.tool, division.databases]
    if given['division'] != ours:
        raise Cannot('%s was found with the server, the load tool and the databases on processors '
                     '%s, and here they are on %s: look again with this --division' % (
                         name, given['division'], ours))
    wanted = [*servers, *(name for name in map(programs_of.found_as, servers)
                          if name in programs_of.LOOKED_FOR)]
    if missing := [name for name in wanted if name not in given['servers']]:
        raise Cannot('%s has no settings for %s: look for them too, or leave it out with '
                     '--servers' % (name, ', '.join(missing)))
    return given['servers']


def names_of(text, known, option):
    names = text.split(',')
    if not set(names) <= set(known) or len(set(names)) != len(names):
        raise Cannot('--%s takes some of %s, each once, with a comma between them' % (
            option, ', '.join(known)))
    return names
