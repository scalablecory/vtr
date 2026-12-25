# Self-review: short names, a machine without IPv6, and `dns-windows`

- Date: 2026-12-24. Phase 12m, batch 5, third part: the search list, IPv4 sockets where there
  is no IPv6, `dns-windows` with `iphelper::read_name_settings`, and the base that the
  finished forms share.
- Branch `net-service-apis`, reviewed at `1d3bdf567`. The lead accepted all five items. The
  merge waits for two lines in `web` and `web-host`; how it went is not known here.

## Process

- **I built an exception that a rule forbids.** Names under a machine's own `.local` domain
  went to its servers, as systemd-resolved does. I had a test, two mutation entries, header
  comments and a paragraph of 0248 for it before I wrote the compliance row, whose "SHOULD
  NOT" made me look up `plan/rules.md` item 6. The matrix row comes first when a change
  decides what is sent.
- **The first run on the real system paid at once.** The PC's first name server was dead, and
  looking into that showed that an IPv6 server without a way there cost 2 s of each lookup.
  No scripted test had asked for it. That was right to do with the first working version.
- The search list and the machine without IPv6 were written for Linux and then shared. Since
  `dns-windows` was in the same batch, the base could have come first.

## Inefficiency

- One chain of four mutation runs held the tree for its whole length, while only Markdown
  could be edited. It ran before the last code decision, so 24 entries ran again after it.
- `check.py list --exact dns` names tests that a preset does not have, and `check.py test`
  stops at the first such name without running the others. The Windows run of `dns`'s tests
  took five calls: `dns_frames`, `dns_first_runs`, `dns_linux_test` and `net_config_test`
  each ended one.

## Rework

- `rewrap.py --fix` on whole files joined the one-line fields of three READMEs (`Untrusted
  input:`, `Footprint gate:`) into one paragraph, and broke the first line of three
  changelogs. I put them back by hand. I had passed line numbers behind a file name, which
  the tool takes for a file after `--fix`, and it had rewritten the files before it failed.
- clang-tidy ran for the first time after the last code commit and found a moved forwarding
  reference and two capturing coroutine lambdas in a test. The worker brief says to run the
  lint step after a component's first commit; I did not.
- `dns-linux`'s tests failed on linux-aarch64, whose emulator has no io_uring. `vtr_test`
  leaves out a test that names `uring` in its own `DEPS`, and these reached it through
  `dns-linux`.
- A mutant survived that wrote one element past an array on the stack. The fix was to have no
  array: `search_list::set` takes any range.

## The work product

- `machine_resolver` and `searching_resolver` are bases with protected members, and
  `search_for(Self&)` is a static template because a coroutine of the base has to reach its
  derived class. It works and is hard to read. A member that holds the settings' source, in
  place of a derived class, may be simpler. Not worth doing before a fourth user.
- `system_resolver` grew from 3,728 to 5,296 bytes, 1,500 of them for six suffixes of the
  longest length. One text of 1 KB with offsets would do. Worth doing only if somebody puts
  many of them on a small machine, which no operating system's program does.
- 519 corpus files are most of the diff's file count.

## Scripts and tools

- `check.py test`: run the names that a preset has, and list the others at the end. It would
  have saved four calls.
- `rewrap.py`: leave alone a line that begins with a README field (`Untrusted input:`,
  `Footprint gate:`, `Compliance matrices`) and a changelog's "Versions follow" line; and
  refuse all its arguments before it writes any file.
- `vtr_test`: decide "needs io_uring" from the dependencies' dependencies too.

## Instructions

- The worker brief has the lint step after the first commit in a long paragraph under
  "Commits and gates". I had read it and missed it twice in this phase.

## Recommendations

- rule (`protocols.md`): write or change the matrix row before the code, when a change
  decides what goes on the wire.
- script (`check.py test`): absent names are listed, and the rest run.
- script (`rewrap.py`): the README fields, and arguments checked before writing.
- code (`cmake/vtr.cmake`): `vtr_test` finds `uring` through its dependencies.
