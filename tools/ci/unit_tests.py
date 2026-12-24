#!/usr/bin/env python3
"""Runs the tools' unit tests for `tools/ci.sh deps`, as `python3 -m unittest discover -q -s
tools/tests` does.

  tools/ci/unit_tests.py              every tools/tests/test_*.py, and fails when a test
                                      opened a document of the checkout and its file is not
                                      in deps_reach.py's DOCUMENT_TESTS: a change of that
                                      document alone would leave the test out
  tools/ci/unit_tests.py --documents  only the DOCUMENT_TESTS, for a change of documents

Which documents are opened, also by the Python programs a test starts, is recorded by
tools/ci/opened/sitecustomize.py."""
import glob
import os
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import deps_reach  # noqa: E402

OPENED = os.path.join(HERE, 'opened')


class FileSuite(unittest.TestSuite):
    """The tests of one file: what they open is recorded under its name."""

    def __init__(self, tests, name):
        super().__init__(tests)
        self.name = name

    def run(self, result, debug=False):
        os.environ['VTR_OPENED_BY'] = self.name
        return super().run(result, debug)


def load(directory, names):
    suite = unittest.TestSuite()
    for name in names:
        os.environ['VTR_OPENED_BY'] = name  # a module may read a document as it loads
        suite.addTest(FileSuite([unittest.TestLoader().discover(directory, name)], name))
    return suite


def unlisted(log, listed):
    """{test file: a document it opened} of those not in `listed`."""
    found = {}
    with open(log) as f:
        for line in f:
            name, _, document = line.rstrip('\n').partition('\t')
            if name not in listed:
                found.setdefault(name, document)
    return found


def main(argv, root=deps_reach.ROOT, listed=deps_reach.DOCUMENT_TESTS):
    directory = os.path.join(root, 'tools', 'tests')
    names = sorted(os.path.basename(p) for p in glob.glob(os.path.join(directory, 'test_*.py')))
    gone = sorted(set(listed) - set(names))
    if gone:
        print('[FAIL] unit_tests: DOCUMENT_TESTS (tools/ci/deps_reach.py) names no test file: '
              + ', '.join(gone))
        return 1
    if argv == ['--documents']:
        names = sorted(listed)
    elif argv:
        print(__doc__)
        return 2
    fd, log = tempfile.mkstemp(prefix='vtr-opened-')
    os.close(fd)
    try:
        os.environ.update(VTR_OPENED_LOG=log, VTR_OPENED_ROOT=root, PYTHONPATH=os.pathsep.join(
            [OPENED] + [p for p in [os.environ.get('PYTHONPATH')] if p]))
        # This process started without it.
        sys.path.insert(0, OPENED)
        sys.modules.pop('sitecustomize', None)
        import sitecustomize  # noqa: F401  its import installs the recorder
        sys.path.remove(OPENED)
        result = unittest.TextTestRunner(verbosity=0).run(load(directory, names))
        extra = unlisted(log, listed)
    finally:
        os.unlink(log)
    for name, document in sorted(extra.items()):
        print('[FAIL] %s opens %s: name it in DOCUMENT_TESTS (tools/ci/deps_reach.py), or a '
              'change of documents alone would leave it out' % (name, document))
    return 0 if result.wasSuccessful() and result.testsRun and not extra else 1


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
