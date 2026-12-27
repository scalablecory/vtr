"""What tools/usage/careless.py says of its runs: bytes that are no text as escapes, the bad lines
alone, and the bad ones that are known.

careless_known.json is a list of {"example": NAME, "trials": [as the lines name them], "why": what
is wrong and why it stays}. Such a line is `open`, not `bad`, and fails no run. An entry goes in
the commit that repairs the example: one whose trial is no longer bad fails the run."""
import json
import pathlib

KNOWN = pathlib.Path(__file__).with_name('careless_known.json')


def escaped(text):
    """The text with what no terminal and no `grep` takes for text as an escape: `\\x00`."""
    return ''.join(c if c.isprintable() else c.encode('unicode_escape').decode() for c in text)


def load_known(path=KNOWN):
    """{example: {trial: why}} of the list. Raises ValueError for an entry that says nothing."""
    known = {}
    for entry in json.loads(pathlib.Path(path).read_text(encoding='utf-8')):
        if set(entry) != {'example', 'trials', 'why'} or not entry['trials'] or not entry['why']:
            raise ValueError('%s: an entry needs example, trials and why: %s' % (path, entry))
        known.setdefault(entry['example'], {}).update(
            dict.fromkeys(entry['trials'], entry['why']))
    return known


def only_bad(text):
    """The bad lines of what was printed of examples, each under its command line."""
    kept, head = [], None
    for line in text.splitlines():
        if not line.startswith('  '):
            head = line
        elif line.startswith('  bad '):
            kept += [head] * (head is not None) + [line]
            head = None
    return ''.join(line + '\n' for line in kept)
