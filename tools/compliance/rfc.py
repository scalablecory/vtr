#!/usr/bin/env python3
"""What an RFC requires, from its text.

    rfc.py NUMBER WORD             each sentence with WORD and a MUST, SHOULD or MAY (REQUIRED,
                                   SHALL, RECOMMENDED and OPTIONAL too), after its section
    rfc.py NUMBER WORD --any       each sentence with WORD
    rfc.py NUMBER --section N      the section word for word, without the sections below it;
                                   N is `9.3.6`, `B.2`, or the title of one without a number

WORD is found in any case, also inside a word. An RFC from before RFC 2119 (1997) that has no
such word in capitals is searched for them in small letters, and a line says so.
`compliance.py uncited SPEC` lists the sections of an RFC whose requirements no row cites.

The text comes once from https://www.rfc-editor.org with curl, and is kept in
$XDG_CACHE_HOME/vtr/rfc (~/.cache/vtr/rfc): no text of an RFC is committed. Page headers and
footers are taken out. A sentence is what ends in a full stop, a question mark or a colon, so
the items of a list are sentences of their own, and a table or a drawing may come as one."""
import argparse
import os
import re
import subprocess
import sys
import tempfile

URL = 'https://www.rfc-editor.org/rfc/rfc%d.txt'
KEY_WORDS = r'\b(?:MUST|SHOULD|MAY|REQUIRED|SHALL|RECOMMENDED|OPTIONAL)\b'
FIRST_WITH_KEY_WORDS = 2119
NUMBER = r'\d+(?:\.\d+)*|[A-Z](?:\.\d+)+'
# `3.2.  Title`, `3.2 Title`, `Appendix A.  Title`, `A.1.  Title`
HEADING = re.compile(r'^( *)(?:Appendix ([A-Z])|(%s))(?:\. *|:? +)(\S.*)$' % NUMBER)
# A line of the table of contents: the title, dots or a gap, the page.
CONTENTS = re.compile(r'^(.*?\S)(?: ?(?:\. ?){2,} *| {3,})\d+$')
# A heading without a number: each of its longer words has a capital.
UNNUMBERED = re.compile(r"[A-Z][\w']*(?: (?:[A-Z][\w']*|\w{1,3}))*$")
FOOTER = re.compile(r'\S.*\[Page [\divxlc]+\]$', re.I)
ENDS = ('.', ':', '?', '!')
# Where a full stop ends no sentence: the words before it, or the number of a list's item.
ABBREVIATION = re.compile(r'(?:\b(?:e\.g|i\.e|etc|vs|cf|al|Sec|Sect|Fig|No)|\b[A-Z]|^\d+)\.$')


class NoText(Exception):
    """The RFC's text could not be fetched; str() says why."""


def cache_dir():
    base = os.environ.get('XDG_CACHE_HOME') or os.path.expanduser('~/.cache')
    return os.path.join(base, 'vtr', 'rfc')


def text_of(number):
    """The text of the RFC, from the cache or fetched into it."""
    path = os.path.join(cache_dir(), 'rfc%d.txt' % number)
    if not os.path.exists(path):
        os.makedirs(cache_dir(), exist_ok=True)
        fd, new = tempfile.mkstemp(dir=cache_dir())
        os.close(fd)
        try:
            # -q: no ~/.curlrc, so that the request holds nothing of this machine's user.
            p = subprocess.run(['curl', '-q', '-fsS', '--proto', '=https', '--max-time', '60',
                                '-o', new, URL % number], capture_output=True, text=True)
            if p.returncode:
                raise NoText('RFC %d: %s' % (number, p.stderr.strip() or 'curl failed'))
            os.replace(new, path)
        except OSError as e:
            raise NoText('RFC %d: curl: %s' % (number, e)) from None
        finally:
            if os.path.exists(new):
                os.remove(new)
    with open(path, encoding='utf-8', errors='replace') as f:
        return f.read()


def lines_of(text):
    """The text's lines without the pages: a paragraph that runs over a page is whole."""
    out, pages = [], text.replace('\r', '').split('\f')
    for i, page in enumerate(pages):
        lines = [l.rstrip() for l in page.split('\n')]
        if i:  # the header, and the blank lines around it
            while lines and not lines[0]:
                lines.pop(0)
            lines = lines[1:] if len(pages) > 1 else lines
            while lines and not lines[0]:
                lines.pop(0)
        while lines and not lines[-1]:
            lines.pop()
        if lines and FOOTER.search(lines[-1]):
            lines.pop()
        while lines and not lines[-1]:
            lines.pop()
        if out and lines and (out[-1].endswith(ENDS) or HEADING.match(lines[0])
                              or HEADING.match(out[-1])):
            out.append('')
        out += lines
    return out


def heading(line):
    """(number, title, how far it is indented) of a line that may be a section's heading."""
    m = HEADING.match(line)
    return m and (m.group(2) or m.group(3), m.group(4).strip(), len(m.group(1)))


def same_title(a, b):
    """Whether two titles begin alike: a long one is broken in the contents."""
    a, b = (re.sub(r'[\W_]+', '', t).lower() for t in (a, b))
    n = min(len(a), len(b), 16)
    return n > 0 and a[:n] == b[:n]


def follows(number, before):
    """Whether a section `number` can come next after `before` (None at the start)."""
    if before is None:
        return number in ('0', '1')
    if number == 'A':
        return before[0].isdigit()
    a, b = before.split('.'), number.split('.')
    if b == a + ['1'] or b == a + ['0']:
        return True
    if len(b) > len(a) or b[:-1] != a[:len(b) - 1]:
        return False
    old, new = a[len(b) - 1], b[-1]
    if old.isdigit() and new.isdigit():
        return int(new) == int(old) + 1
    return len(old) == len(new) == 1 and ord(new) == ord(old) + 1


def sections(text):
    """[(number or '', title, its lines)] in the text's order, '' and '' for what comes before
    the first. A line is a heading when the table of contents has it, or when it is not
    indented and its number can come next; the contents themselves are no section."""
    lines = lines_of(text)
    contents = {}
    for line in lines:
        m = CONTENTS.match(line)
        found = m and heading(m.group(1).rstrip(' .'))
        if found:
            contents.setdefault(found[0], []).append(found[1])
    out, last, seen = [('', '', [])], None, set()
    for i, line in enumerate(lines):
        found = heading(line) if not CONTENTS.match(line) else None
        blank = i == 0 or not lines[i - 1]
        if found and blank:
            number, title, indent = found
            if number not in seen and (
                    any(same_title(title, t) for t in contents.get(number, ())) or
                    indent == 0 and follows(number, last)):
                out.append((number, title, []))
                last = number
                seen.add(number)
                continue
        elif blank and UNNUMBERED.match(line) and i + 1 < len(lines) \
                and not lines[i + 1]:
            out.append(('', line, []))
            continue
        out[-1][2].append(line)
    return out


def sentences(lines):
    """The sentences of a section's lines."""
    out = []
    for paragraph in re.split(r'\n\s*\n', '\n'.join(lines)):
        # A word broken at its hyphen (`link-` and `local`, `MUST-` and `10`) is one again.
        begin, words = 0, ' '.join(re.sub(r'(\w-)\n\s*(?=\w)', r'\1', paragraph).split())
        # `a name that ends in ".local." MUST be sent` is one sentence.
        for m in re.finditer(r'[.:?!]["\')]* +(?=["\'(\[]*[A-Z0-9])(?!%s)' % KEY_WORDS, words):
            part = words[begin:m.end()].strip()
            if not ABBREVIATION.search(part):
                out.append(part)
                begin = m.end()
        out.append(words[begin:].strip())
    return [s for s in out if s]


def key_words(number, text):
    """(the pattern that finds a requirement in the RFC, whether it takes small letters)."""
    small = number < FIRST_WITH_KEY_WORDS and not re.search(KEY_WORDS, text)
    return re.compile(KEY_WORDS, re.I if small else 0), small


def requirements(number, text):
    """[(section number, title, its sentences with a key word)], those without any left out."""
    rx = key_words(number, text)[0]
    found = ((n, title, [s for s in sentences(lines) if rx.search(s)])
             for n, title, lines in sections(text))
    return [f for f in found if f[2]]


def name_of(number, title):
    return ('%s %s' % (number, title)).strip() or 'before section 1'


def show_section(text, wanted):
    """The section's text, or None."""
    for number, title, lines in sections(text):
        if wanted.rstrip('.') == number or not number and title and \
                wanted.lower() == title.lower():
            return '\n'.join([name_of(number, title)] + lines).rstrip()
    return None


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0],
                                 formatter_class=argparse.RawDescriptionHelpFormatter,
                                 epilog=__doc__.split('\n\n', 1)[1])
    ap.add_argument('number', type=lambda s: int(s.lower().removeprefix('rfc')))
    ap.add_argument('word', nargs='?')
    ap.add_argument('--any', action='store_true')
    ap.add_argument('--section', metavar='N')
    a = ap.parse_args(argv)
    if (a.word is None) == (a.section is None):
        ap.error('give WORD or --section N')
    try:
        text = text_of(a.number)
    except NoText as e:
        print('[FAIL] %s' % e)
        return 2
    if a.section:
        found = show_section(text, a.section)
        print(found or '[FAIL] RFC %d has no section %s; it has %s' % (
            a.number, a.section, ', '.join(n or t for n, t, _ in sections(text)[1:])))
        return 0 if found else 1
    rx, small = key_words(a.number, text)
    count = 0
    for number, title, lines in sections(text):
        hits = [s for s in sentences(lines) if a.word.lower() in s.lower()
                and (a.any or rx.search(s))]
        if hits:
            print(name_of(number, title))
        for s in hits:
            print('    ' + s)
        count += len(hits)
    print('rfc.py: RFC %d: %d sentence(s) with "%s"%s%s' % (
        a.number, count, a.word, '' if a.any else ' and a requirement',
        '; it is older than RFC 2119 and has no MUST in capitals, so "must" counts too'
        if small and not a.any else ''))
    return 0 if count else 1


if __name__ == '__main__':
    sys.exit(main())
