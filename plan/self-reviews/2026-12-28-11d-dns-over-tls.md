# Self-review: DNS over TLS and EDNS(0)

- **Date, task:** 2026-12-28, phase 11d's first half, decision 0284.
- **Branch:** `worktree-agent-ad126ddd2d1ad6777`, 16:07 to 18:47, last commit ae030425a.
  Merged into `pc-line` without conflicts, by the lead's word; its round was not over when
  this was written.
- **From the lead:** weigh the design from memory, the fault that only the twin found, and
  which tests found the real faults, for the 10-minute rule.
- Times and counts are from this session's transcript and logs. "Judged" marks an
  estimate.

## Which look found which fault

Faults of the product, not of a test. The time is the test's own, without its build.

| Fault | Found by | Its time |
|---|---|---|
| The design is wrong against the RFCs in eight places (below) | reading the RFC texts | some 3 minutes |
| An answer with a long or looping chain of CNAMEs ends the stream for all questions | the first reader, `unusual.cpp` | not known |
| The other five findings on the core: an answer too long matched by its ID alone, contracts that lead into a panic or a spin | the first reader | not known |
| "Nobody answers" got lost: the resolver gives up a moment before the connection does | `dns_over_tls_test`, "a failure that reaches main through web::client says why", its first run | 0.3 s |
| `dns-linux` did not compile after `machine_resolver` got a fifth parameter | building the users | the build |
| Four faults of the kept connections: the pause ignored, a dead connection that comes back, a question never repeated, a server blamed for our silence | the second reader | not known |
| A machine's first private lookup fails while it waits for its address | `more_seeds.py` over `dns_over_tls_office_test` | 17.6 s for 600 seeds |

**What found nothing in the product:** linux-asan, linux-clang and windows-clang over the
same tests; two fuzz targets for 60 s each; clang-tidy of 105 units (175 s); 54 mutation
entries. The mutations found three weak places in the tests: two cases missing in
`dns_question_stream_test`, and one entry that named a test which cannot see the text. The
closing run of about 7 minutes found that entry and nothing else.

**What I read from it, for the 10-minute rule.** This is one batch.

- The tests that found faults took under 20 s together. Each found its fault the first
  time it ran, or not at all: no rerun on another compiler added one.
- The seed search was the best use of a machine second here. The 20 seeds in the test
  passed on three compilers. So a closing run should search more seeds of the twins that
  the batch touched, for some 20 s, before it repeats anything.
- Building the users is needed when a template's parameters change, and hardly otherwise.
- clang-tidy was the largest part of the closing run. It belongs beside development, on
  the files just written.
- The two readers found the most, and none of what they found had failed a test of mine. A
  shorter run at the end does not replace them.
- This is weak evidence against ASan and fuzzing: the memory here is mostly intrusive
  lists in one thread, and the core had a model test before its fuzz target.

## Eight errors of a design from memory

I wrote the design in some six minutes from memory, said so, and sent it. Reading the
texts afterwards took about three minutes and changed eight things: a `catch` that fell
back to the clear (RFC 8310 5.1, MUST NOT); port 53 allowed (7858 3.1, MUST NOT); padding
on a stream that may be in the clear (7830 6); the wrong size in the OPT record over TLS
(7830 4); a fixed pause after a failure (7858 3.1); one retry too few (7766 6.2.4); an
answer without a question section (7766 7); which FORMERR means "no EDNS" (6891 7).

- The first is the worst. The example for users showed the very thing that the library
  promises not to do. It read well, and an intent check would have liked it.
- I had taken "no question leaves this machine" to forbid `curl` to rfc-editor.org, and
  asked in my report. Asking was right, but before the design and not with it. The rule
  "fetch the text" is in `.claude/rules/protocols.md`, and I had not weighed it against
  the limit.
- I also called session resumption a nicety. It is a MUST in RFC 8310 9 (TFD-1).

## The 48 of 450 starts

A `net::machine` waits up to 40 s for its address, and a lookup has 10 s. Over a cable
that loses 3 % of the frames, DHCP's repeats take longer than 10 s in about one start of
ten.

- **The test as committed missed it.** Its 15 lossy seeds would catch a fault of that rate
  some four times in five (0.893^15 is 0.18), and these did not. A fixed set of seeds
  stays lucky for ever.
- **A cheaper look would have found it:** a case without any loss, in which the address
  comes late. I wrote that case after the fault, "the first private lookup waits for the
  machine's address"; the whole file with it takes 0.4 s.
- **Cheaper still, on paper:** two waits, one inside the other, side by side: 40 s for the
  address, 10 s for the lookup. My table of silences had the lookup, the connection and
  the server, and not the machine below. The question to ask of whatever is wrapped is how
  long each of its calls may wait, and whether the wrapper is as patient.
- `plain.connect` waits for the address, so the plain network never had the fault. The
  wrapper lost a property that nobody had written down.

## Inefficiency and rework

- **A benchmark on a shared machine.** I started one while the owner's desktop lagged. Its
  numbers would have been worthless, and I had to stop it.
- **Waiting.** From 18:14 to 18:31 the batch had only heavy runs left, and waited for
  other gates. I had put off the mutation entries to the end; written with each piece they
  would have been proven an hour before.
- **`check.py lint` said "no changed C++ sources" and passed,** because everything was
  committed. I nearly reported that as the lint. The files have to be named, or
  `--changed REV` given.
- **Two test names in the closing script were guesses** (`net_connect_test`,
  `dns_question_stream_model_test`). They cost a second run. `check.py list --tests` was
  one call away.
- **A loop that waited for itself:** `pgrep -f` with a text that stands in the loop's own
  command line. The worker file forbids it; I saw it and stopped it. The PID of what
  one waits for is the way.
- **`README.md` named `tests/mutations.json` for three commits** before the file was
  there.
- **The tick in 11d came before its checks.** I wrote so in the commit, but a tick that
  needs a sentence beside it is not one yet.
- **An interim report.** The harness asked for one while I waited for the lead's word, so
  the lead got a long report and then a second.

## The work product

- `dns::over_tls` as a network held through every later piece: web pages, `tls::connect`,
  `ntp::ask` and the images needed no change to their calls.
- `kept_connections.hpp` has 526 lines, and `line`, `server` and `asked` point at each
  other. The second reader's faults lay mostly between them. A pure function from
  "what happened" to "what to do", as the protocol rule asks for, would have let a model
  try every order. Worth doing when DNS over QUIC needs the same thing, and not before.
- `net::told_time` has one user besides tests, `pill_box.cpp`. If no second one comes it
  could go back into the example.

## Recommendations

1. **rule (`protocols.md`):** the RFC texts are in the scratchpad before the first line of
   a protocol design. A brief that limits the network says whether rfc-editor.org is open.
2. **rule (`tests.md`):** a wrapper over something that waits gets a table of both waits,
   and one case with the inner wait near its end, without dice.
3. **script:** `check.py gate --only` or the new closing run gets a step "seeds": 20 s of
   `more_seeds.py` over each `sim::search` or seed loop in the batch's changed tests.
4. **script:** `check.py lint` without files, on a clean tree with commits ahead of main,
   lints what the branch changed, or fails and names `--changed`.
5. **agent file:** mutation entries are written and run with each piece, since three
   minutes at the end hold about 25 of them.
6. **agent file:** a worker that waits for the lead's word has a way to say so that is not
   the final report.
