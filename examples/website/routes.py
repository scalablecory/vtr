"""hello-web's routes for the first page: the table as hello.cpp has it, and how the web library's
router takes it apart while it compiles (decision 0259: by the length of the path, then by the
character that tells most of the routes of that length apart, then one comparison). This is a
reading of the text of hello.cpp, because the site's build cannot compile that program for
WebAssembly. make_site.py calls it."""
import html
import re

import tree

METHODS = {'get': 'GET', 'post': 'POST', 'put': 'PUT', 'patch': 'PATCH', 'delete_': 'DELETE',
           'events': 'GET'}  # web/routes.hpp and web/events.hpp
EXAMPLE = '/ntp'
# The time of a match that finds a route of this table, in an order that the processor cannot
# predict: Clang 20, median of 5 rounds, load 0.95, 2026-12-25; the table had no GET /items yet.
TIME, MACHINE = '9.4 ns', 'AMD Ryzen 9 5950X'


def split(text):
    """TEXT at its commas, but for those inside of brackets and strings."""
    out, depth, quoted = [''], 0, False
    for char in text:
        quoted ^= char == '"'
        if not quoted:
            depth += (char in '<({[') - (char in '>)}]')
            if char == ',' and depth == 0:
                out.append('')
                continue
        out[-1] += char
    return [part.strip() for part in out]


def table(program):
    """The routes of hello.cpp, each (its text, method, path, handler, [option])."""
    text, = tree.one(r'\nusing api = web::routes<\n(.*?)\n>;\n', program, "hello.cpp's routes",
                     re.S)
    out = []
    for route in split(text):
        kind, inner = tree.one(r'^web::(\w+)<(.*)>$', route, 'a route in ' + route, re.S)
        path, handler, *options = split(inner)
        if kind not in METHODS or not re.fullmatch(r'"/[^"]*"', path):
            raise tree.Stale('a kind of route that the site does not know: ' + route)
        out.append((route, METHODS[kind], path.strip('"'), handler, options))
    return out


def told_apart(paths):
    """{path: the places that are read to tell it from the others} of PATHS, all of one length:
    the place with the most different characters, the first of several, and so on in each group
    that it leaves."""
    if len(paths) == 1:
        return {paths[0]: []}
    place = max(range(len(paths[0])), key=lambda i: (len({path[i] for path in paths}), -i))
    out = {}
    for char in dict.fromkeys(path[place] for path in paths):
        group = told_apart([path for path in paths if path[place] == char])
        out.update({path: [place, *places] for path, places in group.items()})
    return out


def kind(program, handler):
    """What the capture of a route with one takes: "digits" for a number without a sign."""
    arguments, = tree.one(r'\b%s\(([^()]*)\) \{' % re.escape(handler), program,
                          "the handler " + handler)
    if not re.search(r'std::uint\d+_t \w+$', arguments):
        raise tree.Stale('%s: a kind of capture that the site does not know' % handler)
    return 'digits'


def accepted(option):
    """The type of a web::accepts."""
    return re.sub(r'^web::accepts<"(.*)">$', r'\1', option)


def deciders(routes, path):
    """What tells the routes of one PATH apart, each (the method or the type that the client
    accepts, handler); nothing for a path with one route."""
    same = [route for route in routes if route[2] == path]
    if len(same) == 1:
        return []
    by_method = len({route[1] for route in same}) > 1
    out = [(method if by_method else ' '.join(map(accepted, options)), handler)
           for _, method, _, handler, options in same]
    if len(dict(out)) < len(out):
        raise tree.Stale('%s: routes that neither the method nor the type alone tells apart, '
                         "which the site's steps have no words for" % path)
    return out


def rows(program, routes):
    """The picture: a group of rows for each length, and one for the routes with a capture."""
    ends, handler_of = {}, {}
    for _, method, path, handler, options in routes:
        decides = [word for word, _ in deciders(routes, path)]
        first, *types = [('<i>%s</i>' if word in decides else '%s') % html.escape(word)
                         for word in (method, *map(accepted, options))]
        ends.setdefault(path, []).append('<span>%s <b>%s</b>%s</span>' % (
            first, html.escape(handler), ''.join(' <small>%s</small>' % each for each in types)))
        handler_of[path] = handler
    fixed = [path for path in ends if '{' not in path]
    out = []
    for length in sorted({len(path) for path in fixed}):
        group = told_apart([path for path in fixed if len(path) == length])
        for i, (path, places) in enumerate(group.items()):
            letters = ''.join('<i>%s</i>' % char if at in places else char
                              for at, char in enumerate(path))
            first = '<th scope="rowgroup" rowspan="%d">%d</th>' % (len(group), length)
            out.append('%s<tr data-path="%s" data-places="%s">%s<td><code>%s</code></td>'
                       '<td>%s</td></tr>' % (
                           '<tbody>' if i == 0 else '', path, ' '.join(map(str, places)),
                           first if i == 0 else '', letters, ''.join(ends[path])))
        out.append('</tbody>')
    varied = [path for path in ends if '{' in path]
    out.append('<tbody><tr class="cut"><th scope="rowgroup" rowspan="%d">else</th><td colspan="2">'
               'a path with a number that varies</td></tr>' % (len(varied) + 1))
    for path in varied:
        before, part, after = tree.one(r'^([^{]*)(\{\w+\})([^{]*)$', path,
                                       'one capture in the route ' + path)
        out.append('<tr data-before="%s" data-kind="%s" data-after="%s"><td colspan="2">'
                   '<code><i>%s</i> <u>%s</u>%s</code> %s</td></tr>' % (
                       before, kind(program, handler_of[path]), after, before, part,
                       ' <i>%s</i>' % after if after else '', ''.join(ends[path])))
    out.append('</tbody>')
    return '\n'.join(out), fixed, varied


def example(routes, fixed):
    """The steps of EXAMPLE in words, for a page without its script (page/routes.js has them for
    any path, in the same words)."""
    if EXAMPLE not in fixed:
        raise tree.Stale('no route %s in hello.cpp, the example of its section' % EXAMPLE)
    same = [path for path in fixed if len(path) == len(EXAMPLE)]
    steps = ['<code>%s</code> has %d characters: %s' % (EXAMPLE, len(EXAMPLE), listed(same))]
    for place in told_apart(same)[EXAMPLE]:
        same = [path for path in same if path[place] == EXAMPLE[place]]
        steps.append('character %d is <b>%s</b>: %s' % (place + 1, EXAMPLE[place], listed(same)))
    told = ['<b>%s</b> %s <code>%s</code>' % (html.escape(word), 'by' if i else 'is answered by',
                                              html.escape(handler))
            for i, (word, handler) in enumerate(deciders(routes, EXAMPLE))]
    if not told:
        raise tree.Stale('%s has one route, and its steps are those of two' % EXAMPLE)
    steps.append('the whole path matches: ' + ', '.join(told))
    return ''.join('<li>%s</li>' % step for step in steps)


def listed(paths):
    words = ['<code>%s</code>' % path for path in paths]
    return ' or '.join([', '.join(words[:-1]), words[-1]] if words[1:] else words)


def values(program):
    """What the names of the section in page/index.html stand for."""
    routes = table(program)
    picture, fixed, varied = rows(program, routes)
    if not varied:
        raise tree.Stale('no route of hello.cpp has a capture, and the page names one')
    headers = sorted((tree.ROOT / 'libraries/net/web/include/vtr/web/detail').glob('*.hpp'))
    refused, = tree.one(r'"web: (two routes match the same requests, [^("]+?) \(',
                        '\n'.join(path.read_text(encoding='utf-8') for path in headers),
                        "the compiler's words on two routes")
    return {
        'routes': 'using api = web::routes&lt;\n%s\n&gt;;' % '\n'.join(
            '  <span class="route">%s%s</span>' % (
                html.escape(text, quote=False), ',' if i < len(routes) else '')
            for i, (text, *_) in enumerate(routes, 1)),
        'lengths': picture, 'route_count': str(len(routes)), 'example': EXAMPLE,
        'steps': example(routes, fixed),
        'varied': '<code>%s</code>' % html.escape(varied[0]),
        'refused': refused, 'route_time': TIME, 'route_machine': MACHINE,
    }
