"""What tools/cmake_tests.py read of a preset, kept in build/cmake-tests/ until something that it
depends on has changed. The CMake files of 14 presets took most of a minute to read, and the tools
that ask for them (mutate.py --since, component_users.py) read them anew in every call.

The interpreter asks the world outside only through an `Asked`, which notes each question with its
answer: the text of a file, whether a path is there, a variable of the environment, where a program
is. A kept interpreter is used when every one of these questions has the same answer now, so a file
that comes, goes or changes counts whether or not git knows it, and no time of a file is trusted.
The reader's own code, Python and the checkout's place count too (`maker`). Whatever cannot be
read back is read anew: this may cost time, never a wrong answer.

It is not kept when one question had two answers during one reading (another program was changing
the files), nor where the checkout has no build directory."""
import hashlib
import os
import pickle
import platform
import re
import shutil
import sys
import tempfile

WHERE = os.path.join('build', 'cmake-tests')


def digest(text):
    return hashlib.sha256(text.encode('utf-8', 'surrogatepass')).hexdigest()


def text_of(path):
    with open(path, errors='replace') as f:
        return f.read()


def lines_of(path, regex=None, count=None):
    """file(STRINGS): what it chose is the answer, not the file: /proc/cpuinfo has another text
    every time, and the same flags."""
    lines = text_of(path).splitlines()
    if regex is not None:
        lines = [s for s in lines if re.search(regex, s)]
    return lines if count is None else lines[:count]


QUESTIONS = {'text': text_of, 'lines': lines_of, 'exists': os.path.exists,
             'isdir': os.path.isdir, 'isfile': os.path.isfile, 'env': os.environ.get,
             'which': shutil.which}


class Asked:
    """The questions of one reading: {(question, its arguments): the answer, a text as its
    digest}. `steady`: whether each had one answer all the time."""

    def __init__(self):
        self.answers, self.steady = {}, True

    def ask(self, question, *args):
        answer = QUESTIONS[question](*args)
        noted = digest(answer) if question == 'text' else answer
        if self.answers.setdefault((question, *args), noted) != noted:
            self.steady = False
        return answer

    def holds(self):
        """Whether each question has the same answer now."""
        now = Asked()
        try:
            for question in self.answers:
                now.ask(*question)
        except OSError:
            return False
        return now.answers == self.answers


def maker(root):
    """What the reading depends on besides its questions."""
    here = os.path.dirname(os.path.abspath(__file__))
    return (root, sys.version, sys.executable, platform.machine(),
            *(digest(text_of(os.path.join(here, f))) for f in ('cmake_kept.py', 'cmake_tests.py')))


def path_of(root, preset):
    return os.path.join(root, WHERE, preset + '.pickle')


def load(root, preset):
    """The kept interpreter, or None."""
    try:
        with open(path_of(root, preset), 'rb') as f:
            if pickle.load(f) != maker(root):  # before the rest, which older code may not fit
                return None
            asked, it = pickle.load(f)
        return it if asked.holds() else None
    except Exception:  # noqa: BLE001  a file cut short raises nearly anything
        return None


def save(root, preset, asked, it):
    """Keeps `it`, whole or not at all: others may be reading or writing the same file."""
    if not asked.steady or not os.path.isdir(os.path.join(root, 'build')):
        return
    folder, tmp = os.path.join(root, WHERE), None
    try:
        data = pickle.dumps(maker(root)) + pickle.dumps((asked, it))
        os.makedirs(folder, exist_ok=True)
        fd, tmp = tempfile.mkstemp(dir=folder, suffix='.tmp')
        with os.fdopen(fd, 'wb') as f:
            f.write(data)
        os.replace(tmp, path_of(root, preset))
    except (OSError, pickle.PicklingError, AttributeError, TypeError):
        # A full disk, or a module that a test loaded under another name.
        if tmp and os.path.exists(tmp):
            os.remove(tmp)


def kept(root, preset, read):
    """The interpreter of `preset`: the kept one, else what `read(asked)` gives."""
    it = load(root, preset)
    if it is None:
        asked = Asked()
        it = read(asked)
        if type(it).__module__ != '__main__':  # nobody else could read it back
            save(root, preset, asked, it)
    return it
