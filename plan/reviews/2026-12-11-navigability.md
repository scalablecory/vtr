# Navigability review: how well an agent finds its way in the code base

Index: ids none. Subject: How well an agent finds its way in the code base (7 findings numbered 1 to 7; open: 1, the remaining splits, phase 13h D3 and D7; 4 and 5, `## Files` in phase 13h D17 and the short opening in `plan/upkeep.md`).

2026-12-11, branch `nav-review`, from 07bc0438. A survey, not a code review: sizes,
layout, names, documents and the lookup tools, measured from a fresh worktree. Nothing
was changed. Recommendations are proposals for the owner.

## Verdict

Good, with a short list of outliers. The layout is regular, the dependency rules hold
mechanically, every component is documented to one template, and most files fit a
context window many times over. What costs an agent time is concentrated in about fifteen
large files, in search noise from fuzz corpora, and in the always-loaded and
often-read documents growing past their own rules.

## Measurements

| Question | Result |
|---|---|
| Components | 65 with a `CMakeLists.txt` (50 in `libraries/`, 15 in `hal/`); median about 600 lines of code |
| `.cpp`/`.hpp` files | 716 files, 174,339 lines; 636 (89%) under 500 lines, 690 (96%) under 1,000 |
| Files of 1,000 lines or more | 26, holding 27% of the lines; 4 of 2,000 or more |
| Dependency rules | `check_deps.py build/linux-gcc`: 67 libraries, 0 errors |
| Component READMEs | 65 of 65; `Verification` and `Not supported` in all 65, `Known hazards` in 60 |
| Public headers with a file comment | all (none found without one in its first 12 lines) |
| READMEs with a file map | 0 |
| Lines over 100 columns in sources | 25 |
| Tracked files | about 11,100; 9,590 have no extension and nearly all are fuzz corpus entries |

## What works

- **One shape everywhere.** `libraries/<area>/<name>/{include,src,tests,benchmarks,examples}`
  and the same README sections mean a component read once teaches the rest.
- **`tools/check.py list`** answers the question an agent otherwise guesses at: the
  directory, target, include path and namespace of a component, its tests, and each test
  case with `file:line`. That last part makes even a 5,000-line test file addressable.
- **Separation of concerns is enforced, not hoped for.** check-deps passes; protocol
  cores are sans-I/O (`tcp::connection` takes segments and time, sockets live in
  `netstack`); OS and device names stay in `hal/` and `platforms/`.
- **Section markers** (`// --- zero window and the persist timer ---`) in the large files.
- **Plans are split** into an index, phase files, history, rules and reviews, so a
  session reads the phase it works on and not the whole roadmap.

## Findings

1. **A few files are too large to hold whole.** Tests: `tcp_test.cpp` 5,101 lines,
   `ipv6_test.cpp` 4,985, `ipv4_test.cpp` 3,571. Sources: `tcp.cpp` 2,297 (one function,
   `connection::next_output`, is about 357 lines; `process_ack` about 217),
   `stack_ipv6.cpp` 1,922, `http2/src/connection.cpp` 1,305. Headers that are whole
   libraries: `exfat.hpp` 1,957, `fat.hpp` 1,654, `mdns/responder.hpp` 1,650,
   `http/pipeline.hpp` 1,457, `fmath.hpp` 1,110, `virtio/net.hpp` 1,110. In
   `net/stack.hpp` (1,637) the declaration of `class stack` alone runs from line 650 to
   1,520. Reading one of these costs a large share of a session's context, and an edit
   in a 357-line function needs the whole function in view.
2. **Fuzz corpora drown text searches.** There is no `.ignore`. A search for
   `Content-Length` matches 96 files, 53 of them corpus entries. Globs and file counts
   are dominated the same way (9,590 of about 11,100 tracked files).
3. **`check.py list` configures a build first in a fresh worktree.** `list tcp` took
   180.6 s here, all of it `configure linux-gcc`; the component line printed at once, the
   tests and cases waited. `git cow add` also took over two minutes. A new worktree,
   which is how sub-agents and ad-hoc branches start, pays about five minutes before the
   first lookup.
4. **No README says which file holds what.** The READMEs describe behaviour well, but
   for `netstack` (12 source files), `crypto` (39 files), `async-io` (22) or `http` (11)
   an agent still has to list and grep to find where a concern lives.
5. **README openings are dense.** `tcp/README.md` begins with one sentence of about 130
   words listing every feature. Accurate, but hard to scan for "is X here and where".
6. **Four directories do not match their include path, and several namespaces differ.**
   `async-io` is `vtr/io/`, `executor` is `vtr/exec/`, `simulation` is `vtr/sim/`,
   `netstack` is `vtr/net/`; `allocators` is `vtr::alloc`; `buffer`, `core`, `coro` and
   `pools` share plain `vtr`; `hal/linux/random-linux` installs into `vtr/random/`.
   `list` covers this, but only for an agent that knows to ask.
7. **Documents outgrow their rules.** `PLAN.md` status rows reach 870 characters where
   `CLAUDE.md` asks for one short sentence. `CLAUDE.md` is 22.6 KB and loads in every
   session; about a third is toolchain detail for targets most sessions never build
   (Cortex-M, RV32, the arm64 kernel boards, the namespace lab). `plan/reviews/` holds
   8,093 lines with no index of which findings are still open.

## Recommendations, in order of value for effort

1. **Add a `.ignore`** excluding `**/fuzz/*corpus*/` (and `build/`). One file; about 85% of
   the tracked files drop out of searches and globs. The fuzz tools name their corpus paths explicitly,
   so nothing else changes.
2. **Make `list` work without a configure.** Components, headers and test cases already
   come from the source tree; print those at once and take test names from the
   `CMakeLists.txt` files or a cached list, configuring only when asked to run.
3. **Split the outliers along the seams they already mark.** `tcp_test.cpp` by its
   section comments (basics, zero window, resets, RFC 7323, SACK, RACK, ECN, ...);
   `ipv6_test.cpp` and `ipv4_test.cpp` likewise; `tcp.cpp` into input and ACK
   processing, output (`next_output`, itself cut into steps), timers and recovery;
   `class stack` into per-protocol parts as its `.cpp` files already are; `exfat.hpp`
   and `fat.hpp` into directory, allocation and file parts beside the existing
   `check.hpp`, `format.hpp`, `name.hpp`. Cost to weigh: `tcp_test` builds in six
   feature variants, so more test files mean more targets, or one target from several
   sources.
4. **Add a `## Files` section to the README template** (one line per file: what lives
   there), required by the release check for components with more than three source
   files. About 30 components have that many.
5. **Put a size line in `plan/rules.md` and enforce it softly.** For example: lint warns
   on a source file over 1,000 lines, a test file over 1,500 or a function over 150,
   with a recorded exception list, so the outliers stop growing.
6. **Lead each README with a short summary and a feature list**, not one sentence.
7. **Move per-target toolchain detail out of `CLAUDE.md`** into a `toolchains` skill or
   `design/toolchains.md`, leaving two lines and a pointer; cut `PLAN.md` rows back to
   their rule; give `plan/reviews/` an index with each report's open-finding count.
8. **Rename the four mismatched directories or record why not.** `io`, `exec`, `sim`,
   `net` as directory names would remove a lookup; this touches every include path's
   provenance and the published target names, so it wants a decision record.

## Not examined

Code correctness, test quality, `platforms/` in depth, `research/`, the CMake modules,
and how much context a real task consumes end to end (a measured trial of two or three
typical tasks from a fresh session would test these conclusions).
