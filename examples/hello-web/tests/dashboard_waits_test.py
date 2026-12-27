#!/usr/bin/env python3
"""The dashboard's waits (ctest hello_web_dashboard_waits; decision 0244 amendment A4):
log.js, zones.js and waterfall.js, as the dashboard loads them, in Node with stand-ins for
the page, given /log's lines as the console writes them.

1. a wait's line ("= #N timer, 180 ms left") gives its live row the wait after its state,
   or the wait alone when both do not fit the state's 26 columns;
2. the time left counts down from the line's instant at each drawing, in the console's
   units, and goes under a millisecond or past the deadline;
3. "= #N resumed" and the operation's next progress take the wait away; a wait with no
   deadline ("due") shows its name alone;
4. the text log (log.js) shows no wait's line, and shows the progress beside it.

usage: dashboard_waits_test.py [NODE]
"""
import json
import os
import shutil
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
SITE = os.path.dirname(HERE)

# The page's stand-ins, then the three scripts in the dashboard's order, then the cases:
# each pushes [what, got] to `seen`, printed as JSON.
HARNESS = r"""
const fs = require('fs'), dir = process.argv[1], seen = [];
const el = () => ({textContent: '', style: {}, dataset: {}, childNodes: [], height: 0,
  width: 600, append(...n) { this.childNodes.push(...n.filter(x => typeof x == 'object')) },
  getContext: () => new Proxy({}, {get: () => () => {}, set: () => true})});
const els = {};
global.$ = id => els[id] ??= el();
global.document = {createElement: el, body: {}};
global.getComputedStyle = () => ({getPropertyValue: () => ''});
global.EventSource = function() { this.addEventListener = () => {} };
global.performance = {now: () => 0};
global.setTimeout = () => {};
global.you = 't';
eval(['log.js', 'zones.js', 'waterfall.js'].map(f => fs.readFileSync(dir + '/' + f, 'utf8'))
  .join('\n') + `
const row = id => zr.flat().find(o => o.id == id);
wfLine('+1.000 I mdns  > #7 claim vtr.local');
wfLine('+1.250 I mdns  ~ #7 probe 1 of 3');
wfLine('+1.250 I mdns  = #7 timer, 180 ms left');
seen.push(['too long for both', zState(row(7), 1.25)]);
seen.push(['counted down', zState(row(7), 1.35)]);
seen.push(['under 10 ms', zState(row(7), 1.4255)]);
seen.push(['under a millisecond', zState(row(7), 1.4295)]);
seen.push(['past', zState(row(7), 1.6)]);
wfLine('+1.430 I mdns  = #7 resumed');
seen.push(['resumed', zState(row(7), 1.43)]);
wfLine('+1.430 I mdns  = #7 timer, 180 ms left');
wfLine('+1.610 I mdns  ~ #7 probe 2 of 3');
seen.push(['next progress', zState(row(7), 1.61)]);
wfLine('+2.000 I dhcp  > #9 lease');
wfLine('+2.000 I dhcp  = #9 offer, 3.2 s left');
seen.push(['both fit', zState(row(9), 2.0)]);
seen.push(['seconds', zState(row(9), 3.0)]);
wfLine('+3.000 I dhcp  = #9 offer, due');
seen.push(['due', zState(row(9), 3.0)]);
const lines = () => els.l.childNodes.length;
logLine('+4.000 I dhcp  ~ #9 offer of 10.0.0.5');
const before = lines();
logLine('+4.000 I dhcp  = #9 answer, 3.9 s left');
seen.push(['text log', [before, lines()]]);
`);
console.log(JSON.stringify(seen));
"""

WANTED = [
    ['too long for both', 'timer, 180 ms left'],
    ['counted down', 'timer, 80 ms left'],
    ['under 10 ms', 'timer, 4.5 ms left'],
    ['under a millisecond', 'probe 1 of 3 \u00b7 timer'],  # both fit without the time
    ['past', 'probe 1 of 3 \u00b7 timer'],
    ['resumed', 'probe 1 of 3'],
    ['next progress', 'probe 2 of 3'],
    ['both fit', '\u2026 \u00b7 offer, 3.2 s left'],
    ['seconds', '\u2026 \u00b7 offer, 2.2 s left'],
    ['due', '\u2026 \u00b7 offer'],
    ['text log', [1, 1]],
]


def main():
    node = sys.argv[1] if len(sys.argv) > 1 else shutil.which('node')
    if node is None:
        print('dashboard_waits: SKIP: no node')
        return 77
    out = subprocess.run([node, '-e', HARNESS, SITE], capture_output=True, text=True,
                         timeout=30, check=False)
    if out.returncode != 0:
        print('dashboard_waits: node failed:\n' + out.stderr)
        return 1
    seen = json.loads(out.stdout)
    bad = [(want, got) for want, got in zip(WANTED, seen) if want != got]
    if len(seen) != len(WANTED) or bad:
        for want, got in bad:
            print('dashboard_waits: %s: %r, not %r' % (want[0], got[1], want[1]))
        if len(seen) != len(WANTED):
            print('dashboard_waits: %d cases, not %d' % (len(seen), len(WANTED)))
        return 1
    print('dashboard_waits: %d cases ok' % len(seen))
    return 0


if __name__ == '__main__':
    sys.exit(main())
