"""Records which documents of the checkout a Python process opens, for
tools/ci/unit_tests.py: this directory is first on PYTHONPATH while the tool tests run, so
the programs they start record theirs too. Python imports the module at its start; without
VTR_OPENED_LOG it does nothing.

A line is `<VTR_OPENED_BY><tab><path from the checkout>`. A document handed to another
program by name counts (`git show HEAD:PLAN.md`), but not one of a fixed commit, which does
not change. A program that is not Python and finds documents itself is not seen."""
import os
import re
import sys

NAMED = re.compile(r'(?:(?<=\s)|^)(?:HEAD:)?([\w./-]+\.md)(?=\s|$)')


def install(log, root):
    inside = os.path.realpath(root) + os.sep
    out = os.open(log, os.O_WRONLY | os.O_CREAT | os.O_APPEND | os.O_CLOEXEC, 0o644)
    busy = [False]

    def record(path, base=None):
        path = os.path.realpath(os.path.join(base or os.getcwd(), path))
        name = path[len(inside):]
        if path.startswith(inside) and not name.startswith('build' + os.sep) and \
                os.path.isfile(path):
            os.write(out, ('%s\t%s\n' % (os.environ.get('VTR_OPENED_BY', '?'),
                                         name)).encode())

    def hook(event, args):
        if busy[0] or event not in ('open', 'subprocess.Popen'):
            return
        busy[0] = True  # what this hook does itself raises events too
        try:
            if event == 'open':
                if isinstance(args[0], (str, bytes)) and os.fsdecode(args[0]).endswith('.md'):
                    record(os.fsdecode(args[0]))
            else:
                words = args[1] if isinstance(args[1], str) else ' '.join(
                    os.fsdecode(a) for a in args[1])
                for name in NAMED.findall(words):
                    record(name, args[2] and os.fsdecode(args[2]))
        except (OSError, ValueError, TypeError):
            pass  # a test's own odd argument is not this hook's to report
        finally:
            busy[0] = False
    sys.addaudithook(hook)


if os.environ.get('VTR_OPENED_LOG') and os.environ.get('VTR_OPENED_ROOT'):
    install(os.environ['VTR_OPENED_LOG'], os.environ['VTR_OPENED_ROOT'])
