#!/usr/bin/env python3
"""No two components declare one name in one `detail` namespace, in their public headers.

    tools/lint/detail_names.py [ROOT]     exit 1 when two do, each name with both places

Two libraries that share a namespace (`web`, `web-client` and `web-server` are all `vtr::web`)
share its `detail` too, and neither sees what the other has there. `web-client` and `web-server`
once had a `vtr::web::detail::line` each: a program with both does not compile, and two inline
functions of one signature are worse, for the linker takes either and says nothing. The gate's step
`consumer` compiles all headers in one program, but only for a new header, and does not see the
second kind.

Of the names outside `detail` some 45 are in two components (2026-12-27), all on purpose: one for
Linux and one for Windows, one for each board, or overloads. So only `detail` is looked at. There
two pairs are no fault either, functions with another number of parameters (`web` and `web-client`
have an `image_of` and a `place_of` each), and they are left out by that; so is a library for Linux
beside its twin for Windows (`net-linux`, `net-windows`), as no program has both. Nothing is then
left, and in the tree before the repair that `line` alone. `check.py precheck` and the gate run it
when a public header changed."""
import collections
import glob
import os
import pathlib
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import cxx  # noqa: E402

WHERE = ('libraries/*/*/include', 'hal/*/include', 'hal/*/*/include')
DETAIL = re.compile(r'(?:^|::)detail(?:::|$)')
SYSTEM = re.compile(r'-(?:linux|windows)$')


def names(text):
    """[(namespace, name, line, how many parameters)] of what a header declares in a detail
    namespace; no number for what is no function."""
    if 'detail' not in text:
        return []
    return [(d.space, d.name, d.line, len(cxx.params(d.text)) if d.kind == 'function' else None)
            for d in cxx.declarations(cxx.Source(text))
            if d.scope == 'namespace' and DETAIL.search(d.space) and
            re.fullmatch(r'\w+', d.name or '') and
            not re.search(r'::\s*%s\s*\(' % re.escape(d.name), d.text)]


def clash(places):
    """{component: one place} of the components in `places`, [(component, place, parameters)], of
    which two have the same: a function with another number of parameters is another function."""
    out = {}
    for i, (one, where, count) in enumerate(places):
        for other, there, many in places[:i]:
            if SYSTEM.sub('', os.path.basename(one)) != SYSTEM.sub('', os.path.basename(other)) \
                    and (count == many or None in (count, many)):
                out.setdefault(other, there)
                out.setdefault(one, where)
    return out


def twice(root):
    """({(namespace, name): clash's answer} of those that two components have, how many names there
    are, how many headers)."""
    found, headers = collections.defaultdict(list), 0
    for pattern in WHERE:
        for include in sorted(glob.glob(os.path.join(root, pattern))):
            component = os.path.relpath(os.path.dirname(include), root)
            for path in sorted(pathlib.Path(include).rglob('*.hpp')):
                headers += 1
                with open(path, encoding='utf-8') as f:
                    text = f.read()
                for space, name, line, count in names(text):
                    found[space, name].append((component, '%s:%d' % (
                        os.path.relpath(path, root), line), count))
    two = {k: clash(places) for k, places in found.items()}
    return {k: v for k, v in two.items() if v}, len(found), headers


def main(argv):
    root = argv[0] if argv else os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..')
    two, count, headers = twice(root)
    for (space, name), places in sorted(two.items()):
        print('%s::%s is in %d components, so a program with them does not compile, or gets '
              'either in silence; rename one: %s' % (space, name, len(places), ', '.join(
                  places[c] for c in sorted(places))))
    print('detail_names: %d of %d names in a detail namespace are in two components (%d public '
          'headers)' % (len(two), count, headers))
    return 1 if two else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
