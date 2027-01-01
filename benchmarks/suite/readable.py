"""Reads a result of the load tool (load --result), and says in one line what is wrong with one that
is damaged, before anybody computes with it. compare.py uses it."""
import datetime
import json
import math

FORMAT = 'vtr load result 3'  # load/result.hpp writes it: change both


class Unreadable(Exception):
    """The text is for a person."""


class Maybe:
    """A part that can be missing or null."""

    def __init__(self, shape):
        self.shape = shape


# What compare.py reads of load/result.hpp's structs: a type, a dict of parts, or a list of one
# shape for all its members.
ORIGIN = {'commit': Maybe(str), 'changed': Maybe(bool), 'compilers': Maybe([str])}
PROGRAM = {'name': str, 'made_from': ORIGIN, 'processors': int, 'threads': int, 'runs_on': str,
           'start': str, 'arguments': [str]}
TIMES = {'up_to_ns': [int], 'counts': [int], 'most_ns': int, 'unfinished_from_ns': Maybe(int)}
PIECE = {'done': int, 'wrong': int, 'p50_ns': int, 'p99_ns': int,
         'server_processors': Maybe(float), 'server_memory': Maybe(int),
         'server_files': Maybe(int), 'server_threads': Maybe(int),
         'databases_processors': Maybe(float), 'databases_memory': Maybe(int)}
RUN = {'asked': int, 'right': int, 'done_in_time': int, 'went_wrong': int, 'unanswered': int,
       'not_open': Maybe(int), 'rest_seconds': Maybe(float), 'server_share': Maybe(float),
       'server_cores': Maybe([float]), 'databases_share': Maybe(float),
       'server_did': Maybe({'seconds': float, 'frames_between_cores': int, 'cores': [
           dict.fromkeys(('connections', 'passes', 'sleeps', 'interrupts', 'frames_received',
                          'frames_sent'), int)]}),
       'first_port': Maybe(int), 'last_port': Maybe(int),
       'server_memory': Maybe(int), 'latency': TIMES,
       'tool_late': Maybe(TIMES), 'calls': [{'name': str, 'latency': TIMES}], 'course': [PIECE]}
ASKED = {'address': str, 'protocol': str, 'tls': bool, 'scenario': str, 'count': int,
         'connections': int, 'addresses': int, 'at_once': int, 'rate': float,
         'server_cpu': Maybe(int), 'seconds': int, 'warm_up_seconds': int, 'headers': [str]}
FILE = {'began': str,
        'on': {'processor': str, 'processors': int, 'system': str, 'load_before': float},
        'tool': PROGRAM, 'server': PROGRAM,
        'shop': Maybe({'runs_on': str, 'postgres': str, 'memcached': str, 'contract': str,
                       'data': str, 'began': str, 'bytes': int, 'new_orders': int,
                       'cold_used': int, 'cold': int}),
        'loads': [{'asked': ASKED, 'missing': str, 'failed': bool, 'full': str, 'doubts': [str],
                   'runs': [RUN], 'ended': Maybe(str), 'until_then': Maybe([PIECE]),
                   'share_moves': Maybe(float),
                   'tool_was_busy': Maybe(dict.fromkeys(
                       ('threads', 'busiest_thread', 'rate', 'server_share'), float))}]}
KINDS = {str: 'a text', int: 'a whole number that is not negative', float: 'a number',
         bool: 'true or false'}


def fits(value, shape):
    if shape is float:
        shape = (int, float)
    if isinstance(value, bool) and shape is not bool:
        return False
    return isinstance(value, shape) and (isinstance(value, (bool, str)) or
                                         0 <= value < math.inf)


def check(value, shape, where):
    """Raises Unreadable with the place of the first part that is not as it is to be."""
    if isinstance(shape, Maybe):
        if value is not None:
            check(value, shape.shape, where)
    elif isinstance(shape, dict):
        if not isinstance(value, dict):
            raise Unreadable('%s has no parts' % where)
        for name, its in shape.items():
            if name not in value and not isinstance(its, Maybe):
                raise Unreadable('%s.%s is missing' % (where, name))
            check(value.get(name), its, '%s.%s' % (where, name))
    elif isinstance(shape, list):
        if not isinstance(value, list):
            raise Unreadable('%s is no list' % where)
        for i, each in enumerate(value):
            check(each, shape[0], '%s[%d]' % (where, i))
    elif not fits(value, shape):
        raise Unreadable('%s is not %s' % (where, KINDS[shape]))


def check_times(times, where):
    steps, counts = times['up_to_ns'], times['counts']
    if len(steps) != len(counts):
        raise Unreadable('%s has %d steps and %d counts' % (where, len(steps), len(counts)))
    if any(first >= second for first, second in zip(steps, steps[1:], strict=False)):
        raise Unreadable('the steps of %s do not rise' % where)
    if steps and not (steps[-2] if len(steps) > 1 else -1) < times['most_ns'] <= steps[-1]:
        raise Unreadable('the longest time of %s, %d, is not in its last step' % (
            where, times['most_ns']))


def check_run(run, asked, where):
    check_times(run['latency'], where + '.latency')
    if run.get('tool_late'):
        check_times(run['tool_late'], where + '.tool_late')
    count = sum(run['latency']['counts'])
    if not run['right'] <= count <= run['right'] + run['unanswered']:
        raise Unreadable('%s has %d right answers and %d times' % (where, run['right'], count))
    # An answer can come in the measured time and be counted as in time a moment before `right` is
    # counted too.
    if run['done_in_time'] > 1.01 * run['right'] + asked['connections'] * asked['at_once']:
        raise Unreadable('%s has %d answers in time, and %d right ones'
                         % (where, run['done_in_time'], run['right']))
    pieces = sum(each['done'] for each in run['course'])
    if run['course'] and abs(pieces - run['done_in_time']) > (
            0.01 * run['done_in_time'] + asked['connections'] * asked['at_once']):
        raise Unreadable('the pieces of %s have %d answers, and the run %d'
                         % (where, pieces, run['done_in_time']))
    for call in run['calls']:
        check_times(call['latency'], '%s, %s' % (where, call['name']))


def check_calls(runs, where):
    calls = [[call['name'] for call in run['calls']] for run in runs]
    for i, names in enumerate(calls):
        if len(set(names)) != len(names) or names != calls[0]:
            raise Unreadable('%s.runs[%d] has the calls %s, and the first run %s' % (
                where, i, ', '.join(names) or 'none', ', '.join(calls[0]) or 'none'))


def read(name):
    """The file as a dict, with its name as 'file' and the time at which it began as 'at'."""
    try:
        with open(name, encoding='utf-8') as f:
            told = json.load(f)
    except OSError as why:
        raise Unreadable('%s cannot be read: %s' % (name, why.strerror)) from why
    except ValueError as why:
        raise Unreadable('%s is no result of the load tool, or not a whole one' % name) from why
    if not isinstance(told, dict) or 'format' not in told:
        raise Unreadable('%s is no result of the load tool' % name)
    if told['format'] != FORMAT:
        raise Unreadable('%s is of another load tool ("%s") than this program reads ("%s"): '
                         'measure again with the present one, or use the compare.py of the commit '
                         'whose tool wrote it' % (name, told['format'], FORMAT))
    try:
        check(told, FILE, 'the file')
        for i, load in enumerate(told['loads']):
            # Of an earlier load tool, on nearly every run. The times say it, each for itself.
            load['doubts'] = [each for each in load['doubts'] if each != 'the tool was late']
            if load['asked']['seconds'] == 0:
                raise Unreadable('loads[%d].asked.seconds is 0' % i)
            for j, run in enumerate(load['runs']):
                check_run(run, load['asked'], 'loads[%d].runs[%d]' % (i, j))
            check_calls(load['runs'], 'loads[%d]' % i)
        if not told['loads']:
            raise Unreadable('it has no load')
        try:
            told['at'] = datetime.datetime.strptime(told['began'], '%Y-%m-%dT%H:%M:%SZ')
        except ValueError:
            raise Unreadable('the file.began is no time') from None
    except Unreadable as why:
        raise Unreadable('%s is damaged: %s' % (name, why)) from None
    told['file'] = name
    return told
