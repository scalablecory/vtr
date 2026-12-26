"""The program on the first page: hello-web's hello.cpp in some fifteen lines, for make_site.py.

It is condensed: two routes, the handler of one, and `web::run` with a few of its arguments. PARTS
is what the page shows, and each of them stands in hello.cpp, its pieces in the same order,
whatever the spaces and line ends are; when a piece is no longer there, no site is made. A piece
ends at a mark (…), which the page shows, or at a CUT, which it does not: there too something is
left out, and one mark in a list is enough. Tests: tests/make_site_test.py."""
import html
import re

from tree import Stale, read

MARK, CUT = '…', '¦'
PROGRAM = 'examples/hello-web/hello.cpp'
PARTS = ('''\
using api = web::routes<¦
  web::get<"/items/{id}", find>,¦
  web::post<"/items", add>, …>;''', '''\
web::result<item, web::not_found_t>
find(store& db, std::uint32_t id) {
  if (id < db.count)
    return db.items[id];
  return web::not_found();
}''', '''\
int vtr::platform::app_main() noexcept {
  return web::run<api>(store{}, ¦web::https{},
    ¦web::h3{}, ¦web::mdns("vtr"), …,
    ¦web::zoned_display{hello_web::display_look});
}''')


def bare(code):
    """CODE without its spaces, to compare what two layouts say."""
    return re.sub(r'\s+', '', code)


def check(part, program):
    """That the pieces of PART are in PROGRAM, one after the other."""
    whole, at = bare(program), 0
    for piece in filter(None, map(bare, re.split('[%s%s]' % (MARK, CUT), part))):
        found = whole.find(piece, at)
        if found < 0:
            raise Stale("the first page's program: hello.cpp no longer has %s" % piece)
        at = found + len(piece)


def listing(program=None):
    """The condensed program as HTML, checked against PROGRAM."""
    program = read(PROGRAM) if program is None else program
    for part in PARTS:
        check(part, program)
    code = html.escape('\n\n'.join(PARTS).replace(CUT, ''), quote=False)
    return '<i>// hello.cpp</i>\n' + code.replace(MARK, '<i>%s</i>' % MARK)
