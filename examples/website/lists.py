"""The website's lists, read from the documents of the tree: the libraries from the index of the
guides (libraries/USAGE.md) and each guide's first program, the boards from the pages of their
support (platforms/support/). make_site.py calls it."""
import html
import re
from collections import Counter

LEVELS = ('tested', 'emulated', 'modeled', 'host-tested', 'unfinished', 'unstarted')


def tree_link(site, path, words):
    return '<a href="%s/blob/main/%s">%s</a>' % (site.REPOSITORY, path, words)


def first_program(guide):
    """(the words before it, the code) of a guide's first program, or None: some guides are of
    something that has no program of its own."""
    part = re.search(r'\n## A first program\n(.*?)(?=\n## )', guide, re.S)
    code = part and re.search(r'^(.*?)(?:<!-- .*? -->\s*)?```cpp\n(.*?)\n```', part[1], re.S)
    return code and (code[1].strip(), code[2])


def libraries(site):
    """What stands for the names of page/libraries.html."""
    index = site.read('libraries/USAGE.md')
    areas, grades = [], Counter()
    for title, block in re.findall(r'\n### (\w+)\n(.*?)(?=\n### |\n<!-- end)', index, re.S):
        items = re.findall(r'^- \[(.+?)\]\((.+?)\): (.+) \*\*(.+?)\*\*$', block, re.M)
        if len(items) != len(re.findall(r'^- ', block, re.M)) or not items:
            raise site.Stale('a line of libraries/USAGE.md, under ' + title)
        lines = []
        for name, path, says, grade in items:
            grades[grade] += 1
            path = path[3:] if path.startswith('../') else 'libraries/' + path
            program = first_program(site.read(path))
            lines.append('<details><summary><b>%s</b> <span>%s</span> <i%s>%s</i></summary>' % (
                name, site.prose(says), ' class="ready"' if grade == 'shippable' else '', grade))
            if program:
                lines.append('<p>%s</p>\n<pre><code>%s</code></pre>' % (
                    site.prose(program[0].split('\n\n')[0]), html.escape(program[1], quote=False)))
            lines.append('<p>%s</p></details>' % tree_link(site, path, 'The guide of ' + name))
        areas.append((title, '\n'.join(lines)))
    if set(grades) != {'shippable', 'informed demo'}:
        raise site.Stale('the grades of libraries/USAGE.md')
    return {
        'count': str(sum(grades.values())), 'shippable': str(grades['shippable']),
        'areas': ' '.join('<a href="#%s">%s</a>' % (title, title) for title, _ in areas),
        'libraries': '\n'.join('<section class="area" id="%s"><h2>%s</h2>\n%s\n</section>'
                               % (title, title, lines) for title, lines in areas),
    }


def functions(page):
    """[(function, level, whether its code changed since the run that showed it)] of a board's
    page."""
    table = re.search(r'\n## Hardware\n(.*?)(?=\n## |\Z)', page, re.S)
    rows = re.findall(r'^\| (.+?) \| \*\*(.+?)(?: at \w+)?(, changed since)?\*\* \|', table[1],
                      re.M) if table else []
    return [(what, level, bool(changed)) for what, level, changed in rows]


def boards(site):
    """What stands for the names of page/boards.html."""
    index = site.read('platforms/support/README.md')
    known = re.findall(r'^\| \[(.+?)\]\((\S+?\.md)\) \| (.+) \|$', index, re.M)
    out = []
    ran = []
    for name, file, counts in known:
        page = site.read('platforms/support/' + file)
        rows = [row for row in functions(page) if row[1] != 'not needed']
        have = Counter(level for _, level, _ in rows)
        if [have[level] for level in LEVELS] != [int(n) for n in counts.split(' | ')[:-1]]:
            raise site.Stale('%s has other functions than the table of boards says' % file)
        if have['tested']:
            ran.append(name)
        about, = site.one(r'\n\n((?!\*\*|No run|<!--|#|A run)[A-Z][^|]*?)\n\nSee \[', page,
                          'what %s is' % name, re.S)
        at, bar = 0, ''
        for level in LEVELS:  # a square for each function, so that the boards can be compared
            for _ in range(have[level]):
                bar += '<rect class="%s" x="%d" width="8" height="8"/>' % (level, at)
                at += 10
        said = ', '.join('%d %s' % (have[level], level) for level in LEVELS if have[level])
        listed = ''.join('<li><i class="dot %s"></i>%s <span>%s</span></li>' % (
            level, site.prose(what), level + ', its code changed since' * changed)
            for what, level, changed in sorted(rows, key=lambda row: LEVELS.index(row[1])))
        out.append('<details class="board"><summary><b>%s</b> <span><svg viewBox="-1 -1 420 10" '
                   'aria-hidden="true">%s</svg>%s</span></summary>\n<p>%s</p>\n<ul>%s</ul>\n'
                   '<p>%s</p></details>' % (
                       html.escape(name), bar, said, site.prose(about.split('\n\n')[-1]), listed,
                       tree_link(site, 'platforms/support/' + file, 'The tests that show it')))
    levels = re.findall(r'^- \*\*(.+?)\*\*: (.*?)(?=\n- |\n\n)', index, re.M | re.S)
    if not known or [name for name, _ in levels][:len(LEVELS)] != list(LEVELS):
        raise site.Stale('the levels of platforms/support/README.md')
    first = ('Recorded runs on the thing itself: %s, and no other yet.' % ' and '.join(ran)
             if ran else 'No run on the thing itself is recorded yet.')
    used = {level for level in LEVELS if 'class="dot %s"' % level in ''.join(out)}
    return {
        'count': str(len(known)), 'hardware': first,
        'levels': '\n'.join('<div><dt><i class="dot %s"></i>%s</dt><dd>%s</dd></div>' % (
            level, level, site.prose(re.match(r'.*?[.](?=\s|$)', says, re.S)[0]))
            for level, says in levels if level in used),
        'boards': '\n'.join(out),
    }
