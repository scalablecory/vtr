"""Runs primes with a real memcached, and then without."""
import typed

with typed.server() as at:
    typed.run(at, '10000000')
    typed.run(at, '10000000')
    at.stop()
    typed.run(at, '10000000', note='memcached is not running any more')
