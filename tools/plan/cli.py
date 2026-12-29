"""tools/plan.py's command line (its help is the docstring of tools/plan.py)."""
import argparse
import os

from . import move, reorganize, report, resolve, settle, shape

ROOT = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..'))


def main(doc, argv=None, root=ROOT):
    ap = argparse.ArgumentParser(prog='tools/plan.py', description=doc.split('\n\n')[0],
                                 formatter_class=argparse.RawDescriptionHelpFormatter,
                                 epilog=doc.split('\n\n', 1)[1])
    sub = ap.add_subparsers(dest='cmd', required=True)
    lp = sub.add_parser('left', help='the open items of each open phase')
    lp.add_argument('phases', nargs='*', metavar='PHASE',
                    help='phase ids (13h, 12d) or files (plan/phase-13h-workability.md)')
    lp.add_argument('--ids', action='store_true',
                    help='each item with the review ids its first paragraph cites')
    lp.add_argument('--milestone', metavar='M', help='only the phases of milestone M (M5)')
    lp.add_argument('--depth', type=int, default=1, metavar='N',
                    help='levels of items shown (1: top-level only)')
    sub.add_parser('check', help='fail on a phase file with no open item or a stale section')
    sub.add_parser('write', help="regenerate PLAN.md's What's left section")
    sub.add_parser('resolve', help="settle a merge conflict in PLAN.md's What's left section "
                   '(take a side, regenerate, git add); refuses one anywhere else')
    fp = sub.add_parser('find', help='where an item is, by its first line')
    fp.add_argument('needle', metavar='FIRST_LINE')
    fp.add_argument('--done', action='store_true', help='plan/done/ and plan/adhoc/ too')
    mp = sub.add_parser('move', help='move an item word for word to a section (dry run)')
    mp.add_argument('needle', metavar='FIRST_LINE')
    mp.add_argument('--to', required=True, metavar='PHASE',
                    help='a phase id (12g), a plan file, upkeep or tools')
    mp.add_argument('--section', required=True, metavar='HEADING',
                    help="text of the target section's heading")
    mp.add_argument('--label', help='the bullet\'s text (default "From phase N, <parent>:")')
    mp.add_argument('--under', metavar='PARENT', help='only items under a parent holding it')
    mp.add_argument('--write', action='store_true', help='apply the move')
    sp = sub.add_parser('section', help="move a section's own text to another phase's Items "
                        '(dry run)')
    sp.add_argument('phase', metavar='PHASE')
    sp.add_argument('heading', metavar='HEADING')
    sp.add_argument('--to', required=True, metavar='PHASE')
    sp.add_argument('--title', help='its heading there (default: the one it has)')
    sp.add_argument('--write', action='store_true', help='apply the move')
    cp = sub.add_parser('close', help='move a phase without open items to plan/done/ and mend '
                        'the links to it (dry run)')
    cp.add_argument('phase', metavar='PHASE')
    cp.add_argument('--write', action='store_true', help='apply it')
    ep = sub.add_parser('settle', help='move what is done in a plan file to its record in '
                        'plan/done/ (dry run)')
    ep.add_argument('source', metavar='PHASE', help='a phase id, a plan file, upkeep or tools')
    ep.add_argument('--write', action='store_true', help='apply it')
    op = sub.add_parser('out', help='move a section with all below it to another file and '
                        'leave a link (dry run)')
    op.add_argument('source', metavar='FILE')
    op.add_argument('heading', metavar='HEADING')
    op.add_argument('--to', required=True, metavar='FILE')
    op.add_argument('--title', help="the new file's title, when it is not there yet")
    op.add_argument('--bare', action='store_true', help='leave neither heading nor link')
    op.add_argument('--write', action='store_true', help='apply the move')
    dp = sub.add_parser('detail', help="move a long open item's text to a design note and "
                        'leave its first paragraph (dry run)')
    dp.add_argument('needle', metavar='FIRST_LINE')
    dp.add_argument('--to', required=True, metavar='FILE')
    dp.add_argument('--title', help="the note's title, when it is not there yet")
    dp.add_argument('--write', action='store_true', help='apply the move')
    np = sub.add_parser('census', help='is every item that was open at a commit still in the '
                        'plan, done, or dropped with a reason?')
    np.add_argument('rev', nargs='?', default='origin/main', metavar='REV')
    tp = sub.add_parser('start', help='all that is read before one item, on one page')
    tp.add_argument('needle', metavar='FIRST_LINE')
    a = ap.parse_args(argv)
    try:
        if a.cmd in ('section', 'close', 'census', 'start', 'settle', 'out', 'detail'):
            code, lines = {
                'settle': lambda: settle.settle(root, a.source, a.write),
                'detail': lambda: settle.detail(root, a.needle, a.to, a.title, a.write),
                'out': lambda: settle.out(root, a.source, a.heading, a.to, a.title, a.bare,
                                          a.write),
                'section': lambda: reorganize.section(root, a.phase, a.heading, a.to, a.title,
                                                      a.write),
                'close': lambda: reorganize.close(root, a.phase, a.write),
                'census': lambda: reorganize.census(root, a.rev),
                'start': lambda: reorganize.start(root, a.needle)}[a.cmd]()
            print('\n'.join(lines))
            return code
        if a.cmd == 'find':
            n, lines = move.find_lines(root, a.needle, a.done)
            for line in lines:
                print(line)
            return 0 if n else 1
        if a.cmd == 'move':
            code, lines = move.move(root, a.needle, a.to, a.section, a.label, a.under,
                                    a.write)
            for line in lines:
                print(line)
            return code
        if a.cmd == 'resolve':
            code, lines = resolve.resolve(root)
            for line in lines:
                print(line)
            return code
        if a.cmd == 'left':
            for line in report.left(root, a.phases, a.milestone, a.depth, a.ids):
                print(line)
            return 0
        if a.cmd == 'write':
            text = report.P.read(root, 'PLAN.md')
            new = report.splice(text, report.section(root))
            if new != text:
                with open(os.path.join(root, 'PLAN.md'), 'w', encoding='utf-8') as f:
                    f.write(new)
                print("plan: wrote PLAN.md's What's left section")
            else:
                print("plan: PLAN.md's What's left section is current")
            if shape.write(root):
                print('plan: %s allows less now' % shape.RATCHET)
            return 0
        problems, notes = report.check(root)
    except ValueError as e:
        print('plan: %s' % e)
        return 1
    for n in notes:
        print('plan: note: %s' % n)
    for p in problems:
        print('plan: %s' % p)
    print('plan: check: %s' % ('ok' if not problems else '%d problems' % len(problems)))
    return 1 if problems else 0
