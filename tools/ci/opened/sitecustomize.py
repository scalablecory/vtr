"""Records which files of the checkout a Python process reads, for tools/ci/unit_tests.py:
this directory is first on PYTHONPATH while the tool tests run, so the programs they start
record theirs too. Python imports the module at its start; without VTR_OPENED_LOG it does
nothing.

A line is `<VTR_OPENED_BY><tab><kind><tab><what>`, outside the checkout's build/:

  open    a file opened, a module's source for its cached bytecode; a document handed to
          another program by name counts (`git show HEAD:PLAN.md`), but not one of a
          fixed commit, which does not change
  dir     a directory listed (not unittest's own search for the test file, nor an
          import's search of sys.path: the module it finds is an `open`)
  whole   a program that is not a recorded Python started where it can read the
          checkout (its working directory or an argument there), or a Python child
          given an environment without this record: what it reads is not seen, so a
          change anywhere may change the test's outcome

unit_tests.py fails a run when a test opened a document and is not one of DOCUMENT_TESTS,
and `--affected` runs only the test files whose record a change reaches."""
import os
import re
import sys

NAMED = re.compile(r'(?:(?<=\s)|^)(?:HEAD:)?([\w./-]+\.md)(?=\s|$)')
CACHED = re.compile(r'^(.*)/__pycache__/([^/.]+)\.[^/]+\.pyc$')


def install(log, root):
    inside = os.path.realpath(root) + os.sep
    build = inside + 'build' + os.sep
    out = os.open(log, os.O_WRONLY | os.O_CREAT | os.O_APPEND | os.O_CLOEXEC, 0o644)
    busy, said = [False], set()
    by = os.environ.get('VTR_OPENED_BY', '?')

    def write(kind, what):
        if (kind, what) not in said:
            said.add((kind, what))
            os.write(out, ('%s\t%s\t%s\n' % (by, kind, what)).encode())

    def checkout(path, base=None):
        """PATH's name from the checkout's root, or None when it is not in it (or is in
        build/)."""
        path = os.path.realpath(os.path.join(base or os.getcwd(), path)) + os.sep
        if not path.startswith(inside) or path.startswith(build):
            return None
        return path[len(inside):-1] or '.'

    def record(path, base=None):
        name = checkout(path, base)
        if name is None:
            return
        m = CACHED.match(name)
        if m:
            name = '%s/%s.py' % m.groups()
        if os.path.isfile(os.path.join(inside, name)):
            write('open', name)

    def listed(path):
        if isinstance(path, int):
            return
        frame = sys._getframe(2)
        while frame is not None:
            name = frame.f_code.co_filename
            if name.endswith(os.path.join('unittest', 'loader.py')) or \
                    name.startswith('<frozen importlib'):
                return  # discovery looking for the test file, or an import for a module
            frame = frame.f_back
        name = checkout(os.fsdecode(path) if path is not None else '.')
        if name is not None:
            write('dir', name)

    def started(executable, args, cwd, env):
        words = [args] if isinstance(args, (str, bytes)) else list(args)
        words = [os.fsdecode(w) for w in words]
        for name in NAMED.findall(' '.join(words)):
            record(name, cwd and os.fsdecode(cwd))
        program = os.path.basename(os.fsdecode(executable or words[0]).split()[0])
        traced = program.startswith('python') and (env is None or 'VTR_OPENED_LOG' in env)
        for w in words[1:]:  # -I, -E and -S each keep this module from loading
            if not w.startswith('-') or w.startswith('--'):
                break
            traced = traced and not set(w[1:]) & set('IES')
        if traced:
            return
        here = os.fsdecode(cwd) if cwd else os.getcwd()
        reads = checkout(here) is not None or any(
            os.path.isabs(w) and checkout(w) is not None for w in words[1:])
        if reads:
            write('whole', '%s in %s' % (program, checkout(here) or here))

    def hook(event, args):
        if busy[0] or event not in ('open', 'subprocess.Popen', 'os.listdir', 'os.scandir'):
            return
        busy[0] = True  # what this hook does itself raises events too
        try:
            if event == 'open':
                if isinstance(args[0], (str, bytes)):
                    record(os.fsdecode(args[0]))
            elif event == 'subprocess.Popen':
                started(*args[:4])
            else:
                listed(args[0])
        except (OSError, ValueError, TypeError, IndexError):
            pass  # a test's own odd argument is not this hook's to report
        finally:
            busy[0] = False
    sys.addaudithook(hook)


if os.environ.get('VTR_OPENED_LOG') and os.environ.get('VTR_OPENED_ROOT'):
    install(os.environ['VTR_OPENED_LOG'], os.environ['VTR_OPENED_ROOT'])
