# Self-review: `.local` names under a listed search domain, and the MUST nobody quoted

- Date: 2026-12-25. Task: decision 0248's open question on `.local` names, built for
  `dns-linux` and `dns-windows`. Plan item: `dns-linux` in
  `plan/phase-12m-apis-from-examples.md`, ticked.
- Branch `net-service-apis`, reported at `26dd50c11`, one commit. The lead merged it from
  there in its own checkout.
- The lead's merge notes: no conflicts, no fixes, no findings. `plan/rules.md` item 6 is
  the Linux lead's, who is asked to name the exception there.

## Process

- **How the MUST went missing.** RFC 6762 section 3 says that a query for a name ending in
  `.local` MUST go to the multicast address, and that a suffix from a search list is no
  exception. I wrote the `.local` part of 0248 and row 31 of `rfc1035.md` on 2026-12-24
  from section 22.1, which speaks of "name resolution APIs and libraries" and says SHOULD
  NOT, and from appendix G. 22.1 looked like the whole rule for a resolver, so I read no
  further. The record then set out a case for and against, with a SHOULD NOT that "can be
  left for a weighed reason", and named no stronger rule.
- The lead's question to the owner repeated the record: "advises against it in general".
  The owner said yes to advice being left. Nothing between the record and the owner looked
  at the RFC again, since each step quoted the one before.
- **How it was found.** The brief asked for 22.1's words in the record. I fetched the RFC
  to quote them, and searched the text for `.local.`. Section 3 was among the first hits.
  I had written the predicate and the change of `search_for` by then, and no test, so it
  cost no rework. It did cost the owner a second question.
- With the deliverable known, I would have read section 3 on 2026-12-24, before the item
  was written as a question.

## Inefficiency

- WebFetch on the RFC gave a cut text: it had item 7 of 22.1 and not item 3, the one I
  asked for. `curl` to a scratch file and `grep` gave everything in one call. For an RFC
  that is the first step, not the second.
- Papers were most of the work: 29 files in the commit, of which 3 are headers with code
  or a comment changed in `dns`, and 2 the systems' headers. The guides, the plan and the
  record were written once for "waits for the owner's word" and again for "accepted" when
  the answer came. The code did not wait and should not have; the texts could have.
- The checks were in proportion: 26 mutation runs, `ci.sh deps` 109 s, the gate 7 min 25
  s.

## Rework

- The record's item, two matrix rows, the last section of two guides and two plan items
  were written twice, for the reason above.
- Six entries of `dns-linux`'s spec went stale with the rewritten lines of `search_for`,
  and `check.py lint` named them at the first format. That worked as it should.

## The work product

- The predicate is in `search_list`, and `resolver.hpp` changed by a word of a comment, so
  a program without a search list did not grow (`dns_first` +0, `host` +304 bytes).
- Refusing the listed domain itself is my reading, and a company whose `corp.local` has a
  website will meet it. It is a hazard in both READMEs. If somebody meets it, the choice
  is one comparison in `has_domain_of`.
- `ndots` with `.local` is tested on Linux alone. Windows has no such setting.

## Scripts and tools

- Nothing in the tree looks at an RFC's text. A tool would have found this:
  `tools/compliance/rfc.py NUMBER WORD`, which keeps the text in `build/` and prints each
  sentence that holds WORD and one of MUST, SHOULD, MAY or NOT, with its section. For 6762
  and `.local` the list has section 3 above 22.1. `compliance.py` could then name the
  sections of that list that no matrix row cites.
- `rfc6762.md` has the responder and the browser in its scope and says so. A resolver's
  duty under the same RFC was in nobody's scope, and no check says that a section with a
  MUST has no row in any matrix.

## Instructions

- `.claude/rules/protocols.md`: "When a change decides what goes on the wire, its row is
  read or written before the code." I did that, for the row that I knew. The rule does not
  say to look for the others.
- The same file on external suites: "Search the RFC for the error code the suite expects
  before choosing." That is the right habit, and it is asked for only after a failure.
- `plan/rules.md` item 6, "none on output", made the item wait for the owner. That worked:
  without it the SHOULD NOT would have been weighed by me and shipped.

## Recommendations

1. **Rule** (`.claude/rules/protocols.md`): before a record, a row or a question proposes
   to leave a requirement, fetch the RFC's text and search all of it for the subject.
   Quote the strongest sentence found with its section and level, and name the search.
   "The RFC advises against it" is not a quotation.
2. **Skill** (`merge-worker`, where the lead asks the owner): a question about a deviation
   carries the RFC's own sentence with its MUST or SHOULD, and the lead looks it up in the
   RFC, not in the worker's record.
3. **Script**: `tools/compliance/rfc.py`, as above. The rule works without it, by `curl`
   and `grep`.
4. **Agent** (`vtr-worker.md`): fetch an RFC with `curl` to a scratch file. A page tool
   that summarizes can leave out the sentence that matters and not say so.
5. **Prompt**: when an answer of the owner is still under question, build the code, and
   write guide and plan texts once the answer is there.
