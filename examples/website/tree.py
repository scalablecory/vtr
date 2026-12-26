"""Reading the tree for the website: its files, what must be found in them, and their Markdown
as HTML. make_site.py and lists.py use it."""
import html
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
REPOSITORY = 'https://github.com/scalablecory/vtr'


class Stale(Exception):
    """The tree does not have what the site repeats, or not as it was."""


def read(path):
    return (ROOT / path).read_text(encoding='utf-8')


def one(pattern, text, what, flags=0):
    """The groups of PATTERN's first match in TEXT; WHAT names it when there is none."""
    found = re.search(pattern, text, flags)
    if not found:
        raise Stale('not found: ' + what)
    return found.groups()


def code(text):
    """TEXT, which is code, as HTML that a narrow line breaks after a "::", "(", "_" or "/", and not
    in the middle of a name."""
    return re.sub(r'(::|\(|_|(?<=\w)/)(?=\w)', r'\1<wbr>', html.escape(text, quote=False))


def prose(markdown):
    """MARKDOWN's bold and code as HTML, its lines joined, and of a link its words."""
    text = html.escape(' '.join(markdown.split()), quote=False)
    text = re.sub(r'\[([^\]]+)\]\([^)]+\)', r'\1', text)
    text = re.sub(r'\*\*(.+?)\*\*', r'<strong>\1</strong>', text)
    return re.sub(r'`(.+?)`', r'<code>\1</code>', text)


def link(path, words):
    """A link to the file PATH of the repository on GitHub."""
    return '<a href="%s/blob/main/%s">%s</a>' % (REPOSITORY, path, words)
