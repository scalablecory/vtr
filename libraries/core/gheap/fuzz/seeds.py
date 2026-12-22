#!/usr/bin/env python3
"""Writes the seed corpus of gheap_fuzz (fuzz/corpus/) in the target's input format.

The format and the numbers of the calls are fuzz/live_ranges.hpp's (enum op, reader): change
both. Each scenario is written for the policies it says something about, so that the fuzzer
starts with inputs that reach a chain handed over, a page taken back, a heap adopted, a
refusal in the middle of a slow path, and a segment's pages returned.

Usage: seeds.py [OUT_DIR]   (default: corpus/ beside this file)
"""
from pathlib import Path
import random
import sys

OPS = ['allocate', 'allocate_fixed', 'free', 'free_sized', 'free_unowned', 'reallocate',
       'collect', 'collect_all', 'flush', 'thread_exit', 'adopt', 'rebuild', 'purge', 'wait',
       'refuse', 'serve', 'settle', 'null', 'allocate_many', 'free_many',
       'give_back']

# The policy byte: 0 to 3 are concurrent hardened, concurrent, local hardened and local; plus
# 4 for small segments and a clock.
CONCURRENT = (0, 1, 4, 5)
ALL = range(8)
REFUSE_HUGE, KEEP_PAGES, NO_HUGE, SMALL_CACHE, TARGET, NO_DELAY = 1, 2, 4, 8, 16, 32


def size(nbytes):
    """The two bytes that reader::size() turns into `nbytes`, or a little less."""
    if nbytes < 2048:
        return [25 << 3 | nbytes >> 8, nbytes & 255]
    exponent = nbytes.bit_length() - 1
    part = ((nbytes - (1 << exponent)) << 11) >> exponent
    return [exponent << 3 | part >> 8, part & 255]


def call(name, *arguments):
    return [OPS.index(name), *arguments]


def join(*calls):
    return [byte for one in calls for byte in one]


def scenarios():
    """(name, policies, options, calls) of each seed."""
    yield 'classes', ALL, 0, join(
        *(call('allocate', 0, *size(n), align)
          for n in (0, 1, 16, 17, 128, 129, 1000, 4096, 32768, 32769, 65536, 1 << 20, 3 << 20)
          for align in (0, 0x80 + 9, 0x80 + 16)),
        *(call('reallocate', 0, which, *size(n), 0)
          for which, n in ((0, 5000), (40, 10), (90, 127), (200, 1 << 20), (255, 2 << 20))),
        call('settle'), call('free_many', 0, 128, 20), call('settle'))
    yield 'fixed_sizes', ALL, SMALL_CACHE, join(
        *(call('allocate_fixed', 0, which) for which in (0, 1, 2, 2, 2, 2, 0)),
        *(call('free_sized', 0, which) for which in (0, 255, 128, 60)),
        call('null', 0), call('purge', 1), call('purge', 16))
    yield 'full_pages', ALL, 0, join(
        *(call('allocate_many', 0, *size(n), 255) for n in (16, 256, 2048, 2048)),
        call('free_many', 0, 200, 255), call('allocate_many', 0, *size(2048), 255),
        call('free_many', 0, 0, 255), call('collect', 0, 3), call('settle'))
    yield 'chains', CONCURRENT, 0, join(
        call('allocate_many', 0, *size(64), 200), call('allocate_many', 1, *size(1000), 60),
        call('free_many', 1, 0, 90), call('free', 2, 255), call('collect', 1, 2),
        call('free_many', 2, 200, 40), call('allocate_many', 0, *size(64), 200),
        call('flush', 2), call('free_unowned', 0, 0), call('free_unowned', 200, 1),
        call('collect', 0, 8), call('settle'))
    yield 'adoption', CONCURRENT, 0, join(
        call('allocate_many', 0, *size(100), 100), call('free_many', 1, 0, 20),
        call('thread_exit', 0), call('free_many', 1, 100, 40), call('free', 0, 7),
        call('allocate', 0, *size(100), 0), call('adopt', 0),
        call('allocate_many', 0, *size(100), 60), call('thread_exit', 1),
        call('reallocate', 1, 50, *size(9000), 0), call('settle'), call('adopt', 1),
        call('collect', 1, 4))
    yield 'rebuilt', ALL, 0, join(
        call('allocate_many', 0, *size(48), 40), call('free_many', 1, 0, 40),
        call('rebuild', 0), call('allocate_many', 0, *size(48), 40))
    for runs in (0, 1, 2):
        yield f'refused_after_{runs}', ALL, SMALL_CACHE, join(
            call('allocate_many', 0, *size(9000), 10), call('refuse', runs),
            call('allocate_many', 0, *size(200000), 30), call('allocate', 0, *size(3 << 20), 0),
            call('reallocate', 0, 0, *size(3 << 20), 0), call('null', 0),
            call('free_many', 0, 0, 5), call('allocate_many', 0, *size(9000), 5),
            call('serve'), call('allocate_many', 0, *size(200000), 20), call('settle'))
    for name, options in (('returned', TARGET), ('kept', TARGET | KEEP_PAGES)):
        yield name, ALL, options, join(
            *(call('allocate_many', 0, *size(n), 60) for n in (30000, 5000, 100000)),
            call('free_many', 0, 0, 80), call('collect', 0, 255), call('collect_all', 0),
            call('allocate_many', 0, *size(30000), 50), call('settle'))
    yield 'given_back', ALL, 0, join(
        *(call('allocate_many', 0, *size(n), 60) for n in (30000, 5000, 100000, 3 << 20)),
        call('free_many', 0, 0, 130), call('free_many', 1, 0, 20), call('give_back', 0),
        call('allocate_many', 0, *size(30000), 50), call('give_back', 1), call('give_back', 0),
        call('allocate_many', 0, *size(5000), 50), call('settle'))
    yield 'cached', (4, 5, 6, 7), SMALL_CACHE, join(
        call('allocate_many', 0, *size(70000), 30), call('free_many', 0, 0, 30),
        call('wait', 5), call('purge', 1), call('allocate_many', 0, *size(70000), 10),
        call('wait', 255), call('collect', 0, 1), call('purge', 16))
    for name, options in (('no_huge', NO_HUGE), ('refused_huge', REFUSE_HUGE | NO_DELAY)):
        yield name, (0, 3, 5), options, join(
            call('allocate_many', 0, *size(4 << 20), 3), call('allocate', 0, *size(100), 0),
            call('free_many', 0, 0, 2), call('allocate_many', 0, *size(4 << 20), 1))


def main():
    out = Path(sys.argv[1]) if len(sys.argv) > 1 else Path(__file__).parent / 'corpus'
    out.mkdir(parents=True, exist_ok=True)
    for name, policies, options, calls in scenarios():
        for policy in policies:
            (out / f'{name}_{policy}').write_bytes(bytes([policy, options, *calls]))
    for policy in ALL:  # and calls of every kind
        source = random.Random(policy)
        (out / f'random_{policy}').write_bytes(
            bytes([policy, source.randrange(64), *source.randbytes(400)]))
    return 0


if __name__ == '__main__':
    sys.exit(main())
