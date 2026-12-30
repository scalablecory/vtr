#!/usr/bin/env python3
"""Asks each server of the suite whether it does what contract.md and techempower.md say, before
anything is measured: conformance.py for its shop and for its TechEmpower tests, by every way that
a curl here speaks, on the processors that it is measured on.

  suite_contract.py FOLDER [--division 1/2/4] [--servers vtr,tokio,aspnet]

It takes about a minute for each server. FOLDER keeps a note for each program, and suite.py
--contract FOLDER takes these in place of asking again: for the same program, with the same settings
and on the same processors. What passed is not asked again here either, and what failed is.
It ends with 0 when all of them do what is said, and with 1 when one does not.
"""
import os
import sys
import time

import suite  # first: it says where lock is
import suite_page
import suite_rows

PARTS = ('me', 'db')  # one row of each part of conformance.py: which one makes no difference


class Contract(suite.Suite):
    def program_digest(self, name):
        return suite.digest(self.programs[name])

    def run(self):
        given = self.given_first
        for row in PARTS:  # what is not built is told before the first minute of cases
            self.take(suite_rows.ROWS[row], given)
            self.look()
        os.makedirs(self.folder, exist_ok=True)
        lines = []
        for row in PARTS:
            self.take(suite_rows.ROWS[row], given)
            for name in self.servers:
                lines += self.asked_one(name)
        well = not any(': FAILED: ' in line for line in lines)
        with open(self.path('page.txt'), 'w', encoding='utf-8') as f:
            f.write('\n'.join(lines) + '\n')
        print('%s The output of the cases is in %s.' % (
            'All do what the contract says.' if well else '\n%s\n' % '\n'.join(lines),
            self.folder))
        return well

    def asked_one(self, name):
        note, began = self.conformance_note(name), time.monotonic()
        if (suite.read_json(note) or {}).get('why'):
            suite.remove(note)
        why = self.conforms(name)
        about = '%s, %s' % (suite_page.TITLES[name], {
            'shop': 'its shop', 'techempower': "TechEmpower's tests"}[self.row.part])
        out = ['%s: %s' % (about, 'FAILED: ' + why if why else 'passed')]
        out += ['  ' + line for line in suite.read_json(note)['left out']]
        print('%s (%.0f s)' % ('\n'.join(out), time.monotonic() - began), flush=True)
        return out


def asked_for(words):
    said = suite.options_of(__doc__).parse_args(words)
    both = suite.made_of(said)
    its = Contract(ways=list(suite_page.WAYS), starts=1, **both)
    its.given_first = both['given']
    return its


if __name__ == '__main__':
    sys.exit(suite.main(asked_for))
