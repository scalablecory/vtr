"""The website's lists, read from the documents of the tree: the libraries from the index of the
guides (libraries/USAGE.md) and each guide's first program, the boards from the pages of their
support (platforms/support/). make_site.py calls it; a new guide or board needs no edit here.
Tests: tests/lists_make_test.py."""
import html
import re
from collections import Counter

import tree

LEVELS = ('tested', 'emulated', 'modeled', 'host-tested', 'unfinished', 'unstarted')
# A guide's grade is about programming with the library. "Shippable" would promise a stranger
# more than that, so the site has words of its own.
GRADES = {'shippable': 'polished', 'informed demo': 'rough edges'}
NOTES = {'hal': '<p>Code for one operating system, processor or device. The page of '
                '<a href="boards.html">the boards</a> says what has run where.</p>\n'}


def first_program(guide):
    """(the words before it, the code) of a guide's first program, or None: some guides are of
    something that has no program of its own."""
    part = re.search(r'\n## A first program\n(.*?)(?=\n## |\Z)', guide, re.S)
    code = part and re.search(r'^(.*?)(?:<!-- .*? -->\s*)?```cpp\n(.*?)\n```', part[1], re.S)
    return code and (code[1].strip(), code[2])


def library(name, path, says, grade, read):
    """A library's line on the page, which opens to its first program."""
    out = ['<details><summary><b>%s</b> <span>%s</span> <i%s>%s</i></summary>' % (
        name, tree.prose(says).replace('?.', '?'),
        ' class="ready"' if grade == 'shippable' else '', GRADES[grade])]
    program = first_program(read(path))
    if program:
        out.append('<p>%s</p>\n<pre><code>%s</code></pre>' % (
            tree.prose(program[0].split('\n\n')[0]), html.escape(program[1], quote=False)))
    out.append('<p>%s%s</p></details>' % (
        '' if program else 'Its guide has no first program. ',
        tree.link(path, 'The guide of ' + name)))
    return '\n'.join(out)


def libraries(read=tree.read):
    """What the names of page/libraries.html stand for."""
    index = read('libraries/USAGE.md')
    areas, grades = [], Counter()
    for title, block in re.findall(r'\n### (\w+)\n(.*?)(?=\n### |\n<!-- end)', index, re.S):
        items = re.findall(r'^- \[(.+?)\]\((.+?)\): (.+) \*\*(.+?)\*\*$', block, re.M)
        if len(items) != len(re.findall(r'^- ', block, re.M)) or not items:
            raise tree.Stale('a line of libraries/USAGE.md, under ' + title)
        lines = []
        for name, path, says, grade in items:
            if grade not in GRADES:
                raise tree.Stale('the grade of %s in libraries/USAGE.md: %s' % (name, grade))
            grades[grade] += 1
            path = path[3:] if path.startswith('../') else 'libraries/' + path
            lines.append(library(name, path, says, grade, read))
        areas.append((title, '\n'.join(lines)))
    if not areas:
        raise tree.Stale('the areas of libraries/USAGE.md')
    return {
        'count': str(sum(grades.values())), 'polished': str(grades['shippable']),
        'areas': ' '.join('<a href="#%s">%s</a>' % (title, title) for title, _ in areas),
        'libraries': '\n'.join('<section class="area" id="%s"><h2>%s</h2>\n%s%s\n</section>' % (
            title, title, NOTES.get(title, ''), lines) for title, lines in areas),
    }


def functions(page):
    """[(function, level, whether its code changed since the run that showed it)] of a board's
    page, without what the board does not need."""
    table = re.search(r'\n## Hardware\n(.*?)(?=\n## |\Z)', page, re.S)
    rows = re.findall(r'^\| (.+?) \| \*\*(.+?)(?: at \w+)?(, changed since)?\*\* \|', table[1],
                      re.M) if table else []
    return [(what, level, bool(changed)) for what, level, changed in rows if level != 'not needed']


def board(name, path, counts, page):
    """A board's line on the page, which opens to its functions. COUNTS are the numbers of its
    functions at each level, as the table of boards has them."""
    rows = functions(page)
    have = Counter(level for _, level, _ in rows)
    if [have[level] for level in LEVELS] != counts or sum(counts) != len(rows):
        raise tree.Stale('%s has other functions than the table of boards says' % path)
    about, = tree.one(r'\n\n([^\n|#*<][^\n|]*)\n\nSee \[', page, 'what %s is' % name)
    squares = ''.join('<i class="square %s"></i>' % level * have[level] for level in LEVELS)
    listed = ''.join('<li><i class="dot %s"></i>%s: <span>%s</span></li>' % (
        level, tree.prose(what), level + ', but its code has changed since that run' * changed)
        for what, level, changed in sorted(rows, key=lambda row: LEVELS.index(row[1])))
    said = ', '.join('%d %s' % (have[level], level) for level in LEVELS if have[level])
    later = sum(changed for _, _, changed in rows)
    if later:
        said += '; the code of %d has changed since the tested run' % later
    return ('<details class="board"><summary><b>%s</b> <span><span aria-hidden="true">%s</span> '
            '%s</span></summary>\n<p>%s</p>\n<ul>%s</ul>\n<p>%s</p></details>' % (
                re.sub(r'(\(\S+\))', r'<i class="one">\1</i>', html.escape(name)), squares, said,
                tree.prose(about), listed,
                tree.link(path, 'The tests, and what is left to do')))


def where_it_ran(names):
    """What the boards' page says first, of the boards with recorded runs. A virtual machine is
    no physical board, and is named apart from them."""
    virtual = [name for name in names if 'virtual machine' in name]
    physical = [name for name in names if name not in virtual]
    said = ('Physical boards with recorded runs: %s.' % ', '.join(physical) if physical else
            'vtr has not run on a physical board yet.')
    return said + ''.join(' The %s has recorded runs.' % name for name in virtual)


def boards(read=tree.read):
    """What the names of page/boards.html stand for."""
    index = read('platforms/support/README.md')
    known = [(name, 'platforms/support/' + file, [int(n) for n in counts.split(' | ')[:-1]])
             for name, file, counts in
             re.findall(r'^\| \[(.+?)\]\((\S+?\.md)\) \| ([\d |]+) \|$', index, re.M)]
    levels = dict(re.findall(r'^- \*\*(.+?)\*\*: (.*?[.])(?=\s)', index, re.M | re.S))
    if not known or not set(LEVELS) <= set(levels):
        raise tree.Stale('the table and the levels of platforms/support/README.md')
    used = [level for i, level in enumerate(LEVELS) if any(counts[i] for _, _, counts in known)]
    ran = [name for name, _, counts in known if counts[0]]
    return {
        'count': str(len(known)),
        'hardware': where_it_ran(ran),
        'levels': '\n'.join('<div><dt><i class="dot %s"></i>%s</dt><dd>%s</dd></div>' % (
            level, level, tree.prose(levels[level])) for level in used),
        'boards': '\n'.join(board(name, path, counts, read(path)) for name, path, counts in known),
    }
