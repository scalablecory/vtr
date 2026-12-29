"""Runs primes with a real memcached, and then without."""
import sys

import typed

with typed.server() as at:
    first = typed.run(at, '10000000')
    second = typed.run(at, '10000000')
    if typed.ON_WINDOWS:
        assert first.endswith('counted now') and second.endswith('as somebody has counted')
        print('SKIP: Windows refuses a connection after two seconds, when primes has ended')
        sys.exit(77)
    at.stop()
    typed.run(at, '10000000', note='memcached is not running any more')
