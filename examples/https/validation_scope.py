"""Invocation selection for the dated M5/M6 validation handoff."""
import re


def tls_selection(args):
    args = list(args)
    scoped = args[-2:] == ['--scope', 'm5']
    if scoped:
        del args[-2:]
    if any(a.startswith('--') for a in args):
        raise ValueError('expected [N/M | SCRIPT...] [--scope m5]')
    part = None
    if len(args) == 1 and re.fullmatch(r'\d+/\d+', args[0]):
        part = tuple(int(x) for x in args[0].split('/'))
        args = []
        if not 1 <= part[0] <= part[1]:
            raise ValueError('invalid partition')
    return args, part, scoped


def selected(script, index, heavy, only, part, scoped):
    if scoped and script == 'test-tls13-minerva':
        return False
    if only and script not in only:
        return False
    return not part or heavy.get(script, index) % part[1] == part[0] - 1


def testssl_selection(args):
    parts = {'1': ['-p', '-s', '-f', '-P', '-S', '-h'], '2': ['-U', '-E', '-c']}
    if args == ['2', '--scope', 'm5']:
        return ['-E', '-c']
    if not args:
        return []
    if len(args) != 1 or args[0] not in parts:
        raise ValueError('expected [1|2] or 2 --scope m5')
    return parts[args[0]]
