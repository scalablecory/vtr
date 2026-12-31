"""How evenly the cores of a machine computed, for the page of suite_check.py, and how evenly they
would by chance alone.

A machine of several cores finds the core of a connection by a hash of its addresses and ports. For
TCP the load tool takes the ports as the system hands them out. For HTTP/3 each connection has a
UDP port of its own, drawn at random (load/machine_windows.cpp asks Windows for that). No hash
spreads drawn ports evenly: with 128 of them on 8 cores the fullest core has 1.4 times the mean.
"""
import functools
import math

BY_CHANCE = 'h3'  # the way whose ports are drawn
OUTSIDE = 0.05  # of all draws are below the range that is told, and as many above it
HEAD = (
    'HOW EVENLY ITS CORES COMPUTED: at each share the time of the busiest core over the mean of',
    'all, which core that was, and the processor time for a request, of all cores together.')
DRAWN = (
    'By HTTP/3 a connection comes to a core by a UDP port that is drawn at random. "By chance" is',
    'where 9 of 10 such draws lie when each connection makes as much work: a number inside it says',
    'nothing against the server. With more connections it is narrower.')


def _of_one_core(mean):
    """How likely each count of connections is for one core that gets them one by one, `mean` in
    all, up to a common factor: the first count, and the list. What is left out is less than one in
    10**15."""
    middle, wide = int(mean), int(9 * math.sqrt(mean)) + 20
    first = max(0, middle - wide)
    below, above = [1.0], [1.0]
    for count in range(middle, first, -1):
        below.append(below[-1] * count / mean)
    for count in range(middle + 1, middle + wide + 1):
        above.append(above[-1] * mean / count)
    return first, below[:0:-1] + above


def _together(one, other):
    first, second = one[1], other[1]
    out = [0.0] * (len(first) + len(second) - 1)
    for i, a in enumerate(first):
        for k, b in enumerate(second, i):
            out[k] += a * b
    return one[0] + other[0], out


def _none_above(most, of_one, connections, cores):
    """How likely it is, up to a common factor, that so many connections come to these cores and
    none of them has more than `most`."""
    first, likely = of_one
    likely = likely[:most + 1 - first]
    out, power, left = (0, [1.0]), (first, likely), cores
    while True:
        if left % 2:
            out = _together(out, power)
        left //= 2
        if not left:
            break
        power = _together(power, power)
    at = connections - out[0]
    return out[1][at] if 0 <= at < len(out[1]) else 0.0


@functools.lru_cache
def by_chance(connections, cores):
    """The fullest core's part over the mean, when each connection comes to any core alike: the
    range that has 9 of 10 draws."""
    mean = connections / cores
    of_one = _of_one_core(mean)
    enough = of_one[0] + len(of_one[1]) - 1
    always = _none_above(enough, of_one, connections, cores)

    def fewest(part):
        low, high = math.ceil(mean) - 1, enough  # the first is too few
        while high - low > 1:
            middle = (low + high) // 2
            if _none_above(middle, of_one, connections, cores) >= part * always:
                high = middle
            else:
                low = middle
        return high / mean
    return fewest(OUTSIDE), fewest(1 - OUTSIDE)


def share_line(load):
    """Of one load at a share: '25 %: 1.46 (core 3, with 24 connections), 23.9 us'; empty when the
    machine did not say what each of several cores computed."""
    run = load['runs'][0] if load['runs'] else {}
    cores = run.get('server_cores') or []
    if len(cores) < 2 or not sum(cores) or not run['done_in_time']:
        return ''
    busiest = cores.index(max(cores))
    did = run.get('server_did')
    return '%d %%: %.2f (core %d%s), %.1f us' % (
        load['asked']['server_cpu'], max(cores) * len(cores) / sum(cores), busiest,
        ', with %d connections' % did['cores'][busiest]['connections'] if did else '',
        1e6 * sum(cores) * load['asked']['seconds'] / run['done_in_time'])


def lines_of(loads, way):
    """What the page says below the name of a row and way: a line for each number of connections."""
    asked = {}
    for load in loads:
        if line := share_line(load):
            asked.setdefault((load['asked']['connections'], len(load['runs'][0]['server_cores'])),
                             []).append(line)
    return ['with {:,} connections: '.format(connections) + '; '.join(its) + (
        '. By chance %.2f to %.2f' % by_chance(connections, cores) if way == BY_CHANCE else '')
            for (connections, cores), its in asked.items()]
