#!/usr/bin/env python3
"""Shows whether ../../each_way.py is still needed: whether answers of memcached in WSL go on when a
program on Windows asks much on one connection.

  relay_try.py [PAIRS [OWED]]         # 4 pairs, with 18,000 questions that have no answer yet

By turns it asks over a connection for each way and over one for both. On 2026-12-30 the second
stood still in 8 of 8 runs, with 18,000 and with 40,000, and the first in none. When a later WSL
passes both a few times, each_way.py can go. Started by hand: it needs Windows, takes some 10
seconds for a pair, and is not for a time at which something is measured."""
import os
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, '../..'))
import beside  # noqa: E402
import database  # noqa: E402


def computed(process):
    """Seconds."""
    with open('/proc/%d/stat' % process.pid, encoding='ascii') as f:
        words = f.read().rpartition(')')[2].split()
    return (int(words[11]) + int(words[12])) / os.sysconf('SC_CLK_TCK')


def main():
    given = [int(word) for word in sys.argv[1:]]
    pairs, owed = given + [4, 18_000][len(given):]
    stores = database.Databases()
    stood = {'two': 0, 'one': 0}
    with tempfile.TemporaryDirectory(prefix='relay-try-') as stores.sockets:
        stores.each_way = database.free_port()
        try:
            stores.start_memcached()
            stores.start_each_way()
            for _ in range(pairs):
                for how, port in (('two', stores.each_way), ('one', stores.memcached)):
                    before = computed(stores.running['each_way'])
                    done = subprocess.run(
                        [beside.of_ours(), 'relay', '5', str(port), str(owed), how], cwd='/mnt/c',
                        stdin=subprocess.DEVNULL, capture_output=True, text=True, timeout=120,
                        check=False)
                    stood[how] += done.returncode != 0
                    print('%s: %s%s' % (
                        how, (done.stdout + done.stderr).strip(),
                        '; each_way.py computed %.2f s' % (
                            computed(stores.running['each_way']) - before)
                        if how == 'two' else ''), flush=True)
        finally:
            stores.stop()
    print('stood still: a connection for each way in %d of %d, one for both in %d of %d' % (
        stood['two'], pairs, stood['one'], pairs))
    return 1 if stood['two'] else 0


if __name__ == '__main__':
    sys.exit(main())
