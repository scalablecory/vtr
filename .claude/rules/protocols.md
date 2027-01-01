---
paths:
  - "libraries/net/**"
  - "libraries/security/**"
  - "research/protocols/**"
---

# Protocol libraries and compliance matrices

## Shape: a sans-I/O core and a driver

A protocol's decisions ("what to send next", "what this reply means") are plain
functions over state, with time passed in as an argument; a driver does the I/O, the
timers and the coroutines around them. Example: `libraries/net/ntp`
(`engine.hpp`, `judge_reply`); `quic`, `http2`, `tcp` and `tls` have the same shape.
`dhcp`, `dhcp6`, `dns` and `mdns` predate it (their state machines are coroutines of a
`client<Socket, Timers>` template): when one is next opened for a feature, lift its
decisions into plain functions first. Test and mutate the core before writing the driver,
while state no test can tell apart is still cheap to remove. Advice; not checked.

## Questions before the first test, for whatever talks to a peer

Answer them in the scratch plan; each answer is a test, against a peer that misbehaves. The
other side is a stranger to a client too.

- What may the peer send while I am not asking, and at each place where a connection is put
  back for later use? Can it answer before I have finished?
- For each loop on input: what ends it when the peer never does, and what may it pile up?
- What if the clock, the authorities, the name servers or the entropy are wrong?
- Before a close that we choose (a stop, an idle bound): what has the peer's application
  not read yet? A peer's stack that acknowledged it may still drop it at the close.
- For each header, method and value that a caller may give: who acts on it, we or the peer?
- When two honest peers are asked and their answers differ or cross: which counts, and can
  the second throw away what the first gave?
- For each thing that we refuse, end or delay, and for each repair that does so: which
  honest peers do the same (a browser that cancels, a slow phone, a router that changes a
  port)? A test for each, before a reader sees it, and a row for each setting that the
  peer's own program can choose (an empty connection ID).
- Does my test client send at the earliest moment that the protocol permits (a request with
  its Finished)? One that waits is a second mode: alone it hides what runs too early.
- Before a repair ends or refuses others until something fits: does it ask first whether any
  number of them helps?
- What does a second protocol for the same server do when each of its requests for memory
  is refused in turn? The first one's sweep is its first test.
- For each error: who reads it, and can they do what it says?
- Is each number in the documents the bound of the whole, or of one step?
- What does a program pay that asks once a second for an hour while one server is dead?
  Measure it before and after each change of a wait or of what is remembered.
- Where does each secret lie after its last use?
- Is a name compared in the same form in which it is used?
- What is on a list of blocked things: in how many other forms does it still work?
- Who can write (text, a slice, a flush, an end, a refusal's page), and what can happen
  meanwhile (a stop, a write under way, a shut window, a reset, others ready)? The table of
  the two is walked once for the design and once for the tests, and a choice (a level) is
  tried at each call that takes it. The stand-in below waits and fails too, and holds what
  the real layer may hold (TCP keeps a `write`'s tail to its turn's end): "that can't
  happen" is said after one case over the native stack, not before. A table of how a read or
  a write ends says which streams permit it: an exchange stream panics when a pending one
  is given up, so each sweep of refused memory runs over one of those too.
- What may a handler have said when its input fails (nothing, a part, a status, a trailer,
  an explicit end)? Each has its answer in a list, the same in every version.
- How much of each pool is held while every stream or connection only waits? A count at the
  end of a test doesn't see it.
- What does a random test forgive? Write it before the code runs, and ask of each clause
  whether the program's user would forgive it too. Each clause that excuses a run cites the
  row of the ends table that allows it: "a refusal excuses the run" hid a close without an
  answer where the table said 503.
- Before a repair in a protocol's core, its rows of the matrix are held against the RFC's
  text, sentence by sentence: two rows said less than it asks, and nobody looked there.

Where a system or another program already decides the same question (which certificates to
trust, which cards to take), its verdict is the measure. Settle each rule by an experiment
against it before the code, over a grid of the cases and not only those one thinks of; and
ship the program that compares both answers over a real machine's data. It has to be able to
show a difference: plant one.

## Requirements, deviations and evidence

- What `implemented`, `partial` and `untested` mean, the protocol-deviation rule (none on
  output; on input only a named compatibility exception; a later RFC's update or a BCP is
  a reason), and the external evidence a protocol library needs: `plan/rules.md`, "What
  implemented means" item 6 and "External test evidence". They are not restated here.
- Before a record, a matrix row or a question proposes to leave a requirement, search the
  whole RFC for its subject, not only the section that names your kind of program, and
  quote the strongest sentence with its section and level. RFC 6762 says SHOULD NOT about
  `.local` in 22.1, "for name resolution libraries", and MUST in 3. Fetch the text with
  `curl` from rfc-editor.org: a page reader may cut it without saying so. The texts are in
  the scratchpad before the first line of a protocol's design, which is never written from
  memory; a brief's limits on the network do not close rfc-editor.org.
- Before a feature's first file, list the events in the life of its program (start, sleep
  and waking, another address, a lost link, the end) and search the RFC for each by its
  everyday words: the MUST about waking stands in RFC 6762's section 8, on probing.
- Before a repair under one section of an RFC, read the whole section and those that it
  cites, and list each MUST with the line of code that has it.
- A change to how TCP or QUIC answers loss is measured at its first commit, before its
  documents: a download over a lossy line, 1,000 seeds, against the code before it
  (`tools/probe.py --at REV`).
- A code comment citing a requirement carries the RFC number when the file implements
  more than one RFC.
- An external suite's failure is classified when it is recorded: a defect against a MUST
  (a fix to make), a missing feature (listed in the README's Not supported), a MAY or
  SHOULD the code chose otherwise (cite the RFC's words), or unexplained. Search the RFC
  for the error code the suite expects before choosing.

## Compliance matrices

- Matrices are in `research/protocols/compliance/`; query them with
  `tools/compliance/compliance.py show SPEC REGEX`, never print one.
- Rows are written by hand from the code and its tests, one at a time; never generated
  in bulk. When a change decides what goes on the wire, its row is read or written before
  the code.
- A matrix the work touches passes `tools/compliance/compliance.py check SPEC`
  (enforced in `ci.sh compliance`: a claim with no test, a test that does not exist, a
  status outside the vocabulary). The cited test cases alone, of the matrices and the
  behaviour surveys in `surveys/`, are also checked by `ci.sh deps` (`compliance.py
  cases`), so a renamed test case fails before a merge.
- A behaviour survey uses `rfc8446.md`'s status words (covered, out of scope, gap) and
  writes another project's source paths without backticks: docs-check reads a backticked
  path as one in this tree. A survey's "covered" row is checked against its test when a
  batch first touches that test. A brief for a survey gives a row cap and the ctest
  names of the suites already wired, and a row matches a suite's case from that suite's
  output, never from memory.
- When a function a row cites is split or renamed, the rows that cite it change in the
  same commit. `compliance.py check` cannot tell a dispatcher from the function holding
  the rule, so this is a review question.
- A standard implemented gets a dated row in `research/protocols/standards.md`, with its
  deviations.
