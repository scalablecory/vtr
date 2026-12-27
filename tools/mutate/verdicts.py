"""The file of a run's verdicts, for a run whose output was cut or lost, for a survivor's
test output and for `--rerun-failed`.

Every run that judges entries writes build/mutate/verdicts/YYYYMMDD-HHMMSS.UUUUUU.jsonl (its
start, UTC), a JSON object a line, each written out as soon as it is known, so that a run
which was killed loses none:

  {"run": [the arguments], "preset", "timeout", "entries": how many, "carried": [PLACE...]}
  {"spec", "index", "entry", "verdict", "why", "seconds", "output"}     one for each entry
  {"spec", "index", "entry", "skips": true}       one whose oracle skips here: no verdict
  {"end": the exit status}                                 missing when the run was killed

A PLACE is {"spec", "index", "entry"}: the spec's path from the checkout's root, or null for
a single mutation. "verdict" is oracle.report's word; "output", only of a verdict that is
no pass, is the end of what the oracle printed. "carried" holds the entries a `--rerun-failed`
run took up: one that it did not judge (another did not build, the time was over) has failed
as before, and the next `--rerun-failed` runs it. The last KEEP files stay."""
import json
import os
import time

KEEP = 10
OUTPUT = 16000  # characters of an oracle's output that a line keeps
FAILED = ('survived', 'invalid', 'unexpected')


def directory(tree):
    return os.path.join(tree.save, 'verdicts')


def files(tree):
    """The tree's verdict files, oldest first."""
    try:
        names = os.listdir(directory(tree))
    except OSError:
        return []
    return [os.path.join(directory(tree), n) for n in sorted(names) if n.endswith('.jsonl')]


class Book:
    """Writes the file of the run of `argv` in `tree` (apply.Tree); `places` ({id(entry):
    (spec path or None, index or None)}) says where each entry is from, `entries` are those
    the run takes up, and `rerun` says that they are failed ones."""

    def __init__(self, tree, argv, preset, timeout, places, entries, rerun=False):
        os.makedirs(directory(tree), exist_ok=True)
        for old in files(tree)[:-(KEEP - 1)]:
            os.remove(old)
        now = time.time_ns()
        self.path = os.path.join(directory(tree), '%s.%06d.jsonl' % (
            time.strftime('%Y%m%d-%H%M%S', time.gmtime(now // 10**9)), now // 1000 % 10**6))
        self.places = places
        self.history = None  # the record of runs, when the caller gives one
        self.file = open(self.path, 'w', encoding='utf-8')
        self.line({'run': list(argv), 'preset': preset, 'timeout': timeout,
                   'entries': len(entries),
                   'carried': [self.place(m) for m in entries] if rerun else []})

    def place(self, m):
        spec, index = self.places.get(id(m), (None, None))
        return {'spec': spec, 'index': index, 'entry': m}

    def line(self, data):
        self.file.write(json.dumps(data) + '\n')
        self.file.flush()

    def add(self, m, verdict, why='', seconds=None, output=''):
        self.line(dict(self.place(m), verdict=verdict, why=why,
                       seconds=seconds if seconds is None else round(seconds, 2),
                       output=output[-OUTPUT:] if verdict in FAILED else ''))
        if self.history is not None:  # tools/ci/history/record.py's Mutations
            self.history.add(m, self.place(m)['spec'], verdict, seconds)

    def skips(self, m):
        self.line(dict(self.place(m), skips=True))

    def end(self, status):
        self.line({'end': status})

    def close(self):
        self.file.close()


class NoBook:
    """In a Book's place where no file is wanted (`--check --compile`, a test)."""

    def add(self, *_, **__):
        pass

    end = skips = add


def read(path, what='verdict'):
    """(the first line's object, the entries' objects) of a verdict file; ValueError when it
    is none. A last line that a kill cut short is left out. With "skips" for `what`, those of
    the entries whose oracle skipped."""
    with open(path, encoding='utf-8') as f:
        lines = f.read().split('\n')
    objects = [json.loads(l) for l in lines[:-1]]  # what follows the last newline is no line
    if not objects or not isinstance(objects[0], dict) or 'run' not in objects[0]:
        raise ValueError('%s is no verdict file of mutate.py' % path)
    return objects[0], [o for o in objects[1:] if what in o]


def failed(path):
    """(the first line's object, the PLACEs of the entries that did not pass in the run of
    `path` and of the failed ones it took up and did not judge, how many it judged)."""
    head, judged = read(path)
    seen = [(o['spec'], o['entry']) for o in judged]
    out = [o for o in judged if o['verdict'] in FAILED]
    out += [o for o in head['carried'] if (o['spec'], o['entry']) not in seen]
    return head, [{k: o[k] for k in ('spec', 'index', 'entry')} for o in out], len(judged)


def locate(place, entries):
    """The index in `entries`, the spec as it is now, of the entry of a PLACE: the same one;
    else, as a failed entry is often edited, the only one of its file with its "why"; else
    the one of its file at its index. None when there is none."""
    index, m = place['index'], place['entry']
    same = [i for i, e in enumerate(entries) if e == m]
    if same:
        return index if index in same else same[0]
    of_file = [i for i, e in enumerate(entries) if e.get('file') == m.get('file')]
    named = [i for i in of_file if m.get('why') and entries[i].get('why') == m['why']]
    if len(named) == 1:
        return named[0]
    return index if index in of_file else None
