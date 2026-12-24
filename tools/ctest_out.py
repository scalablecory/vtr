"""What ctest's closing list says of the tests that failed: their names, and why each did."""
import re

# ctest prints it last, and prefixes a test's own output with the test's number under -V, so
# a test that quotes such a list is not read here:
#   The following tests FAILED:
#   \t  3 - tcp_test (Failed)                      net tcp
FAILED_LIST = re.compile(r'^The following tests FAILED:\n((?:\t *\d+ - .*\n?)+)', re.M)
FAILED_ITEM = re.compile(r'^\t *\d+ - (\S+) \(([^)]*)\)', re.M)
# ctest's words for a test that a signal ended; any other signal it names itself (SIGTRAP).
SIGNALS = {'SEGFAULT': 'SIGSEGV', 'ILLEGAL': 'SIGILL', 'INTERRUPT': 'SIGINT',
           'NUMERICAL': 'SIGFPE', 'Bus error': 'SIGBUS', 'Subprocess aborted': 'SIGABRT',
           'Subprocess killed': 'SIGKILL', 'Subprocess terminated': 'SIGTERM'}


def failed_tests(out):
    """[(test, why)] of the tests ctest lists as failed, `why` naming the signal that ended
    one ('SIGSEGV') and otherwise in ctest's words ('Failed', 'Timeout', 'Not Run')."""
    lists = FAILED_LIST.findall(out)
    return [(name, SIGNALS.get(why, why)) for name, why in FAILED_ITEM.findall(
        lists[-1] if lists else '')]


def signal_of(why):
    """The signal in failed_tests' `why`, or None."""
    return why if why.startswith('SIG') else None


def failed_line(out, most=10):
    """The failed tests on one line for a summary, or None when ctest lists none."""
    failed = failed_tests(out)
    if not failed:
        return None
    more = ', and %d more' % (len(failed) - most) if len(failed) > most else ''
    return 'failed tests: ' + ', '.join(
        name if why == 'Failed' else '%s (%s)' % (name, why) for name, why in failed[:most]) + more
