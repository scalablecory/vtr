"""hello-web's routes for the first page: the table as hello.cpp has it, and the trie that the web
library's compiler-run code builds of it (libraries/net/web, detail/table.hpp, build_trie). This
is a reading of the text of hello.cpp, because the site's build cannot compile that program for
WebAssembly. make_site.py calls it."""
import html
import re

import tree

METHODS = {'get': 'GET', 'post': 'POST', 'put': 'PUT', 'patch': 'PATCH', 'delete_': 'DELETE',
           'events': 'GET'}  # web/routes.hpp and web/events.hpp


class Node:
    """A node of the trie: its number, what its edge says, its routes and its children."""

    def __init__(self, number, name):
        self.number, self.name, self.ends, self.children = number, name, [], []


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


def trie(routes):
    """The nodes of the trie, the root first. A node tries its names in the order in which the
    table has them, then what captures one part of the path, then what takes all the rest."""
    nodes = [Node(0, '/')]
    for number, (_, _, path, _, _) in enumerate(routes):
        at = nodes[0]
        for part in path[1:].split('/') if path != '/' else []:
            found = next((child for child in at.children if child.name == part), None)
            if found is None:
                # Two captures can be one node or two: that depends on their handlers' types.
                if part.startswith('{') and any(
                        child.name.startswith('{') and child.name.endswith('...}') ==
                        part.endswith('...}') for child in at.children):
                    raise tree.Stale('two names for the captures at one place, in ' + path)
                found = Node(len(nodes), part)
                nodes.append(found)
                at.children.append(found)
            at = found
        at.ends.append(number)
    for node in nodes:
        node.children.sort(key=lambda child: child.name.startswith('{') +
                           child.name.endswith('...}'))
    return nodes


def drawn(node, routes):
    """NODE with all that is under it, as an item of a list."""
    ends = ''.join('<span data-route="%d">%s <b>%s</b>%s</span>' % (
        number, routes[number][1], html.escape(routes[number][3]),
        ''.join(' <small>%s</small>' % html.escape(re.sub(r'^web::accepts<"(.*)">$', r'\1', option))
                for option in routes[number][4])) for number in node.ends)
    under = ''.join(drawn(child, routes) for child in node.children)
    return '<li data-node="%d"><code>%s</code><div>%s</div>%s</li>' % (
        node.number, html.escape(node.name if node.number == 0 else '/' + node.name), ends,
        '<ul>%s</ul>' % under if under else '')


def ways(nodes):
    """For each route the numbers of the nodes on its way, the root first."""
    out = {}

    def walk(node, way):
        way = [*way, node.number]
        out.update(dict.fromkeys(node.ends, way))
        for child in node.children:
            walk(child, way)

    walk(nodes[0], [])
    return out


def values(program):
    """What the names of the section in page/index.html stand for."""
    routes = table(program)
    nodes = trie(routes)
    way = ways(nodes)
    code = ['using api = web::routes&lt;']
    for number, (text, *_) in enumerate(routes):
        code.append('  <span class="route" data-route="%d" data-way="%s">%s</span>' % (
            number, ' '.join(map(str, way[number])),
            html.escape(text, quote=False) + ',' * (number + 1 < len(routes))))
    code.append('&gt;;')
    # An example of two routes that go one way as far as they can.
    shared = next(((routes[node.ends[0]][2], routes[child.ends[0]][2]) for node in nodes[1:]
                   for child in node.children if node.ends and child.ends), None)
    if shared is None:
        raise tree.Stale('two routes of hello.cpp with a common beginning')
    web = tree.read('libraries/net/web/README.md')
    made, written = tree.one(r'\n\| Clang 20 \| (\d+) \| (\d+) \| [\d.]+ \| \d+ \| [\d.]+ \|\n',
                             web, "the instructions a request, in web's README")
    refused, = tree.one(r'"web: (two routes match the same requests, [^("]+?) \(', tree.read(
        'libraries/net/web/include/vtr/web/detail/table.hpp'), "the compiler's words on two routes")
    others, = tree.one(r'hand-written dispatcher of the same (\d+) routes', web,
                       "the routes of web's benchmark")
    return {
        'routes': '\n'.join(code), 'trie': '<ul class="trie">%s</ul>' % drawn(nodes[0], routes),
        'route_count': str(len(routes)), 'node_count': str(len(nodes)),
        'shared': '<code>%s</code> and <code>%s</code>' % tuple(map(html.escape, shared)),
        'router_made': made, 'router_written': written, 'router_routes': others,
        'refused': refused,
    }
