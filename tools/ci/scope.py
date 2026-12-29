"""Explicit validation scope and durable selection evidence; no test execution."""
import json
import os

CURRENT = 'full'
DEFERRED = ('test-tls13-minerva', 'https_testssl_2: -U')


def configure(args):
    global CURRENT
    args = list(args)
    CURRENT = 'full'
    if '--scope' in args:
        i = args.index('--scope')
        if i + 1 == len(args) or args[i + 1] not in ('full', 'm5'):
            raise SystemExit('--scope requires full or m5')
        CURRENT = args[i + 1]
        del args[i:i + 2]
    if any(a.startswith('--scope') for a in args):
        raise SystemExit('--scope may appear only once; use --scope full or --scope m5')
    return args


def state_dir(base):
    return base if CURRENT == 'full' else os.path.join(base, 'scope-' + CURRENT)


def selection(base):
    excluded = (r'^https_(tlsfuzzer_[123]|testssl_2)$' if CURRENT == 'm5'
                else r'^https_(tlsfuzzer_[123]|testssl_2)_m5$')
    return list(base) + ['-E', excluded]


def no_tests_note(select):
    return 'the selection `%s` matches no test' % ' '.join(select)


def announce():
    print('ci: scope=' + CURRENT)
    if CURRENT == 'm5':
        for name in DEFERRED:
            print('ci: NOT RUN (deferred to phase 18): ' + name)


def fresh_log(base, name):
    directory = state_dir(base)
    os.makedirs(directory, exist_ok=True)
    path = os.path.join(directory, 'ci-' + name.replace('/', '_') + '.log')
    with open(path, 'w'):
        pass
    return path


def evidence(base, preset, names):
    directory = state_dir(base)
    os.makedirs(directory, exist_ok=True)
    path = os.path.join(directory, preset + '.selection.json')
    data = {'scope': CURRENT, 'selected': list(names),
            'not_run': list(DEFERRED) if CURRENT == 'm5' else []}
    with open(path + '.tmp', 'w') as stream:
        json.dump(data, stream, indent=2)
    os.replace(path + '.tmp', path)
    print('ci: selection evidence: ' + path)
