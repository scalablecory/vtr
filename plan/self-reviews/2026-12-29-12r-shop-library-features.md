# Self-review: what the shop needed of the libraries

- **Date:** 2026-12-29. **Task:** phase 12r, batch 4: one form for every refusal
  (`answer_refusal`), a certificate from two files, `web::at`, the count of statements
  behind others, hexadecimal and base64url; and the shop on vtr with its twin, not yet
  tried by the conformance test. The parts before it, postgres and memcached (batch 3),
  have no review of their own; what they add is under "Rework".
- **Branch:** `shop-server` at 0efb7fee3. **Merged:** 6731c60f6, pushed in 97d8fee69.
- **The lead's notes:** no conflicts. One repair: `plan.py settle 12r`, since the phase
  file was over its size again. After the merge linux-clang (14 tests), linux-asan (6),
  windows-clang (2) and `hello_web_qemu` with HTTP/3 passed.

## Process

The features came before the shop, in one batch with one reader for each of the two risky
ones. That was right. Three things in the order were not:

- **The shop's own table was written last.** The filter for the token, the two addresses
  and the certificate showed at once what the features missed: a fault that only Clang had
  in `detail/behind.hpp`, which no filter test had, and a resolver made for each
  connection to PostgreSQL and memcached, there since batch 3. A first draft of the
  program, compiled and not run, would have found the first before any feature was tested,
  and one look at what it links the second.
- **The images came at the end.** `given_identity.cpp` included a header with
  `std::string`, and qemu-cortex-m and qemu-riscv32 did not build. The rules say to build
  a changed library there at its first build, and a script of mine did so once, before the
  readers' findings, and not after them. The repair took one small header. Had it not been
  found, it would have stopped the next gate of somebody else.
- **The footprint came after all of the first feature.** It was +0 when I handed the code
  to the readers. After their findings it is +13 bytes on kvm-x86_64 and +56 on
  qemu-aarch64 in a program that uses none of it, and I measured that less than an hour
  before the hand-over, with no time to take it apart. I think that the HEAD repairs do
  it, which every program gets, and have not shown it.

## Inefficiency

- **A mutation run of 14 minutes** during which nothing could be built or committed. Six
  short ones, each beside its test, would have left the tree free.
- **Three rebuilds for compile errors in new tests** that the header would have told me,
  such as a narrowing from `int` and an object that no handler took.
- **The gate's clang-tidy of ten components took 5 min 14 s**, and the one fault that the
  gate found was in a step of 3 seconds behind it: an example without a test. `--only
  release` by itself, first, would have said so before.
- **The plan file at its limit of 40 KB.** The merge put it over, `settle` and `detail`
  found nothing to move, and I moved text by hand in two rounds. The lead then had the
  same problem again at the merge.
- **Headers edited while clang-tidy ran over them**, once: the run was thrown away.

## Rework

- **What the two readers found**, thirteen items in all. Those that a table would have
  shown me:
  - The form replaced a body that a handler's own result had written. My question was "who
    refuses?", never "who has already written?".
  - A HEAD with an empty line before it got a body. No test of mine sent a HEAD that was
    not clean from its first byte.
  - Only the first certificate behind the leaf was compared with its signer.
  - "chmod 600 helps" was told to somebody whom it locks out. I had written the message
    for the owner of the file and not asked who else reads it.
- **The six Windows tests.** My first repair was to try again. The cause was a measured
  fact: Windows takes about 2 seconds to refuse a connection to a closed port. I measured
  after the wrong repair, not before it.
- **Five mutants lived** in the last round; four showed a missing case, and one a
  condition that nothing needed.
- **From batch 3:** memcached's `remove` said true and did not last, since a delayed `set`
  could still arrive. A reader found it, and the whole shape of the call changed (decision
  0288). The list of who can leave while something is on its way was missing there too: it
  would have named the asker that has gone, which later lost its place.
- **A number in my notes was wrong:** Tokio's shop has 1,304 lines and not 1,142. I found
  it since the note said "to be computed again".

## The work product

- `answer_refusal` marks a refusal in the answer's content type until the router settles
  it. It works, and is a private meaning in a public field. If a second such mark is ever
  needed, it should be a member of the response. Not worth doing now.
- The errors of a secret file stand in a header of their own only because of the images.
  Whoever adds a member with a `std::string` to a shared type should expect that.
- A certificate's files are read once, at the start. For certificates of 90 days a restart
  is fair. It is an open item.
- The rule for a key file that a group may read is a plan item, with a proposal. Until it
  is code, three ordinary set-ups are refused.
- The shop accepted `Bearer` in one spelling alone, unlike the other two servers. I saw it
  when I read them beside mine for the list of lines, after the hand-over. The list should
  have come with the program.

## Scripts and tools

- **A runner for the parts beside `done`:** I wrote `round50.sh` and its forerunners again
  and again: release and lint, deps, 32-bit probes, footprint, image sizes, one line each,
  with the logs kept. `check.py precheck` has some of it. An option that runs exactly what
  `done` leaves out and the brief for workers asks for would have built the 32-bit presets
  after the readers' findings.
- **`plan.py settle` says "holds nothing that is done and long"** when the file is over
  its size: it could name the longest open items with their bytes, which is what one then
  looks for by hand.
- **A changed copy for a benchmark:** the share of memcached's `k` flag needed an edit of
  two sources, a build, a copy and the edit taken back. `collect.py --ab-rev` does this
  for a revision; one that takes a patch file from the scratch folder would keep the tree
  clean.
- **Lines of source without comments**, for three languages: a `grep -vc` that I typed
  again and again. `tools/size` counts C++ alone.

## Instructions

- "A new or changed library is also built on a 32-bit preset at its first build" does not
  say "and again after the readers' findings". That is when it broke.
- "The end: commit everything, merge `origin/main`, `check.py done`, with nothing between"
  and the lead's "start `done` right after the footprint" were in different orders in my
  round, since the checks after the merge were not green. One sentence could say what
  comes between the merge and `done` when main brought much.
- The lead's message that the branch was merged came before it was. `git log
  origin/main` showed it in the same minute. It cost nothing, since the correction came
  soon; a worker does well to look.

## Recommendations

1. *agent file:* the 32-bit probes and the footprint of a program without the feature run
   again after a reader's findings are repaired, before the hand-over.
2. *agent file:* a feature that a program asks for begins with that program, compiled and
   not run, before the feature's tests.
3. *script:* `check.py` runs what `done` leaves out, by name, with one line for each part.
4. *script:* `plan.py settle` names the longest open items of a file that is too long.
5. *rule (tests):* what writes an answer for others is tried against each who may have
   written one before it.
6. *rule (errors or readme):* a message that tells a person what to type is tried for each
   person who can see it: the owner, a member of the group, root.
7. *code:* take `hello_web`'s +13 and +56 bytes apart (`footprint.py diff --symbols
   --disasm`), and say which repair each comes from.
