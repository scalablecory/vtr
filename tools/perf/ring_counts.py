"""What a program of vtr asked io_uring for, and why it entered the kernel: for one that was built
to count that, as `shop_counted` of benchmarks/suite/servers/vtr/ is.

  now(path)              the counts until now, of all its threads together
  between(then, now)     what came in between
  lines(took, requests)  the same for each request, as text

The program writes them into the file that VTR_RING_COUNTS names, and goes on meanwhile.
"""
import struct

from kernel_side import each

VARIABLE = 'VTR_RING_COUNTS'
# enter_reason in hal/linux/uring/include/vtr/uring/ring_counts.hpp, in its order: change both.
REASONS = {'flush': 'a write that must go at once', 'poll': "the loop's pass",
           'completed': 'completions that wait there', 'before': 'the last before a sleep',
           'sleep': 'a sleep', 'full': 'a full queue', 'close': 'a descriptor that closes'}
OPCODES = 128  # counted_opcodes there
# As in benchmarks/suite/servers/vtr/counted_ring.cpp: change both.
THREADS, PLACE = 256, 1152
# IORING_OP_* of linux/io_uring.h, those that vtr uses.
NAMES = {0: 'nop', 3: 'fsync', 6: 'poll', 9: 'sendmsg', 10: 'recvmsg', 13: 'accept', 14: 'cancel',
         16: 'connect', 22: 'read', 23: 'write', 26: 'send', 27: 'receive', 34: 'shutdown',
         47: 'send without a copy'}
ONE = struct.Struct('=%dQ' % (2 * len(REASONS) + OPCODES))


def now(path):
    """[a sum for each of the numbers of ring_counts.hpp]"""
    with open(path, 'rb') as f:
        told = f.read()
    if len(told) != THREADS * PLACE:
        raise ValueError('%s has %d bytes and not the %d of a program that counts its operations'
                         % (path, len(told), THREADS * PLACE))
    return [sum(its) for its in zip(*(ONE.unpack_from(told, at)
                                      for at in range(0, len(told), PLACE)))]


def between(then, later):
    """{'enters': {reason: n}, 'submitted': {reason: n}, 'operations': {name: n}}"""
    came = [b - a for a, b in zip(then, later)]
    reasons = len(REASONS)
    return {'enters': dict(zip(REASONS, came)),
            'submitted': dict(zip(REASONS, came[reasons:])),
            'operations': {NAMES.get(code, 'operation %d' % code): count
                           for code, count in enumerate(came[2 * reasons:]) if count}}


def lines(took, requests):
    enters, submitted = (sum(took[name].values()) for name in ('enters', 'submitted'))
    if not requests or not enters:
        return ['its rings were not used, or nothing was answered']
    out = ['its rings, for a request: %s calls of io_uring_enter, with %s operations' % (
        each(enters, requests), each(submitted, requests)),
        '   calls  operations  in each  why it was called']
    for why, calls in sorted(took['enters'].items(), key=lambda its: -its[1]):
        if calls:
            out.append('%8s  %10s  %7.2f  %s' % (
                each(calls, requests), each(took['submitted'][why], requests),
                took['submitted'][why] / calls, REASONS[why]))
    return [*out, 'the operations: ' + ', '.join(
        '%s %s' % (each(count, requests), name) for name, count in sorted(
            took['operations'].items(), key=lambda its: -its[1]))]
