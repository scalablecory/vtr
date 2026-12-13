# 2. Measurements

Everything here was measured at commit 730e3108 on 2026-12-13, from a fresh worktree.
Nothing was built or run. The scripts are heuristic scanners, not a compiler, so read
the numbers as estimates: the methods and their known errors are at the end.

## 2.1 Size and growth

The repository's first commit is dated 2026-12-06. It is eight days old.

| End of day | `.cpp`/`.hpp` files | Source lines | Markdown files | Markdown lines | `CLAUDE.md` bytes | Commits that day |
|---|---|---|---|---|---|---|
| 2026-12-06 | 135 | 18,508 | 72 | 3,678 | 8,586 | 15 |
| 2026-12-08 | 246 | 47,401 | 171 | 10,656 | 15,475 | 120 |
| 2026-12-09 | 432 | 83,462 | 241 | 19,614 | 20,963 | 119 |
| 2026-12-10 | 471 | 102,545 | 267 | 21,996 | 21,585 | 63 |
| 2026-12-11 | 713 | 167,991 | 317 | 28,698 | 22,504 | 273 |
| 2026-12-12 | 1,079 | 263,598 | 498 | 58,567 | 23,578 | 260 |
| 2026-12-13 | 1,147 | 283,363 | 525 | 61,677 | 24,678 | 75 (so far) |

- 1,000 commits, 96 of them merges. 99 local branches (82 already merged into main)
  and 24 worktrees; `.claude/worktrees/` holds 21 GB.
- Source lines grew 69% between the navigability survey (2026-12-11, 167,991) and
  today. Markdown doubled in one day (2026-12-12).
- `CLAUDE.md` has grown every day and is 2.9 times its first-day size. The 2026-12-11
  upkeep item cut it from 22,633 to 20,142 bytes; it is 24,678 now, larger than before
  the cut.
- 106 components have a README: 98 under `libraries/` and `hal/`, and 8 under
  `platforms/`. The chapters say which set a count is of. The table's 1,147 source
  files are `.cpp` and `.hpp`; the 1,151 below adds `.h` and `.inc`.

File sizes (1,151 `.cpp`, `.hpp`, `.h` and `.inc` files, 286,435 lines):

| Measure | 2026-12-11 survey | Today |
|---|---|---|
| Files under 500 lines | 89% | 86% (991) |
| Files of 1,000 lines or more | 26, holding 27% of lines | 32, holding 16% of lines |
| Files of 2,000 lines or more | 4 | 2 |
| Largest file | `tcp_test.cpp`, 5,101 | `tls/tests/peer_test.cpp`, 2,296 |

The split work helped: `tcp.cpp`, `tcp_test.cpp`, `ipv4_test.cpp`, `ipv6_test.cpp` and
`sim.cpp` are gone from the list. But the list refilled from new work. `size_check.py`
reports 19 files or functions over the soft limits today. Twelve of them did not exist
or were under the limit when the rule was written two days ago, and two files that
were on its exception list have grown:

- new over-limit files: `hal/xhci/include/vtr/xhci/xhci.hpp` (1,719),
  `hal/xhci/tests/sim_xhci.hpp` (1,557), `libraries/net/quic/src/connection.cpp` (1,737),
  `quic/src/send.cpp` (1,007), `tls/tests/peer_test.cpp` (2,296),
  `exfat/tests/exfat_test.cpp` (1,685), `fat/tests/fat_test.cpp` (1,649);
- files on the exception list that grew anyway: `exfat.hpp` (1,957 to 2,039) and
  `fat.hpp` (1,654 to 1,782);
- new over-limit functions: `tls::server::on_client_hello` (183 lines), `fat::check::scan`
  (198), `sd::testing::sim_card::command` (165), `platform::board::describe` (160),
  `tools/audio-artifacts/export.cpp:run` (237).

A warning that never fails did not stop a single one of these.

## 2.2 Does every type and function have a comment?

No. The scan looked at every declaration at namespace or class scope and asked whether a
comment sits directly above it or trails on its first line.

Public API in headers under `include/` (the surface another component's author reads):

| Kind | Documented | Total | Share |
|---|---|---|---|
| Types with a body (class, struct, enum, concept) | 583 | 1,555 | 37% |
| Type aliases (`using x = ...`) | 46 | 446 | 10% |
| Empty tag and register structs | 42 | 284 | 15% |
| Functions written over more than one line | 1,770 | 3,669 | 48% |
| One-line functions (accessors, forwarding) | 188 | 1,493 | 13% |
| Operators | 13 | 137 | 9% |

By area, for the two rows that matter most:

| Area | Types documented | Multi-line functions documented |
|---|---|---|
| `libraries/core` | 50 of 100 (50%) | 99 of 287 (34%) |
| `libraries/io` | 27 of 75 (36%) | 104 of 277 (38%) |
| `libraries/net` | 125 of 324 (39%) | 389 of 733 (53%) |
| `libraries/platform` | 89 of 189 (47%) | 237 of 496 (48%) |
| `libraries/security` | 37 of 125 (30%) | 150 of 298 (50%) |
| `libraries/storage` | 27 of 72 (38%) | 88 of 154 (57%) |
| `libraries/time` | 67 of 228 (29%) | 248 of 409 (61%) |
| `libraries/media` | 41 of 124 (33%) | 39 of 148 (26%) |
| `hal` | 99 of 275 (36%) | 357 of 738 (48%) |
| `platforms` | 21 of 39 (54%) | 51 of 104 (49%) |

Other scopes, all kinds together:

| Where | Functions documented | Types documented |
|---|---|---|
| Private members in headers | 466 of 1,430 (33%) | 27 of 210 (13%) |
| `detail` namespaces in headers | 172 of 476 (36%) | 39 of 178 (22%) |
| `src/` files, namespace scope (mostly definitions of declared functions) | 28 of 395 (7%) | 2 of 10 |
| `src/` files, anonymous and `detail` helpers | 105 of 323 (33%) | 19 of 56 (34%) |
| Tests: helpers and fixtures | 565 of 3,118 (18%) | 255 of 947 (27%) |

The components at the bottom, by the share of their public header API with a comment:

| Component | Types | Functions (all) |
|---|---|---|
| `media/audio-dynamics` | 1 of 16 | 1 of 34 |
| `media/audio-transition` | 1 of 10 | 0 of 12 |
| `media/audio-process` | 3 of 27 | 0 of 31 |
| `media/audio-meter` | 1 of 6 | 0 of 9 |
| `media/contour` | 2 of 5 | 0 of 13 |
| `hal/e1000` | 4 of 53 | 6 of 34 |
| `io/simulation` | 5 of 43 | 14 of 88 |
| `core/pools` | 2 of 5 | 2 of 21 |
| `hal/dwc2` | 2 of 21 | 4 of 11 |
| `core/wide` | 0 of 9 | 14 of 65 |
| `hal/linux/uring` | 16 of 65 | 24 of 117 |
| `core/coro` | 4 of 9 | 4 of 27 |

Three of these (`pools`, `coro`, `simulation`) are foundations that every other library
calls, and `uring` is the Linux backend. The best-covered large components are
`x509` (77% of functions), `devicetree` (66%), `time/nmea` (55%), `pci` and
`storage/fat` and `exfat` (57%).

What these numbers do and do not say is the subject of [chapter 4](04-comments.md): a
struct whose every field has a trailing comment is counted here as undocumented when
nothing sits above the struct itself, and a file comment that describes the one class in
the file is not credited to the class. So the true share of types an agent can
understand from nearby comments is higher than 37%. The share with a statement of what
the type *is for* and how it is used is about that.

File-level comments: 135 of the 1,151 files start with code and no comment. 17 are public
headers under `libraries/` and `hal/`: 16 in `libraries/media` and `core/memory.hpp`.
18 are `src/` files (all of `hal/linux/uring/src`, `x509/src`,
`tls/src/handshake.cpp` and `record.cpp`, `http/src/parser.cpp`, `simulation/src`). The
rest are tests, benchmarks and examples.

## 2.3 What the comments say

26,734 comment lines against 241,388 code lines: one comment line per nine lines of
code. Density by area, with the content classes found by pattern:

| Area | Comment lines per code line (non-test) | In tests |
|---|---|---|
| `libraries/time` | 0.20 | 0.10 |
| `libraries/core`, `platform`, `hal`, `platforms` | 0.17 | 0.05 to 0.11 |
| `libraries/security` | 0.16 | 0.06 |
| `libraries/io`, `net` | 0.14 | 0.05 to 0.07 |
| `libraries/storage` | 0.12 | 0.07 |
| `libraries/media` | 0.09 | 0.03 |

Of 36,866 comment texts (whole-line and trailing):

| Content | Count | Note |
|---|---|---|
| Names a specification (RFC and section, datasheet, standard) | 2,369 | 17% of comments in `net` code, 15% in `security`, 1% in `core` and `time` |
| Cites a decision record (`decision 00NN`) | 396 | |
| Cites a review finding by id (`P9T-3`, `M3T-14`, `review ...`) | 447 | 200 of them in non-test code |
| Names a plan phase (`phase 13b`) | 75 | |
| Carries a date | 54 | |
| `TODO`, `FIXME`, `XXX`, `HACK` | 0 | |

There is not one `TODO` in 286,000 lines. Unfinished work lives in the plan and the
READMEs' "Not supported" lists, never in the code. That is a strength (no stale
markers) with a cost: at a line that is deliberately incomplete, nothing says so.

## 2.4 Duplication

Exact duplication, as windows of eight normalized code lines that appear in more than
one file:

| | Lines scanned | In a clone with another file | With another component |
|---|---|---|---|
| Non-test code | 101,079 | 2.9% | 2.3% |
| Tests, fuzz, benchmarks | 96,577 | 2.1% | 1.6% |

Low overall, and concentrated in a few pairs:

| Pair | Shared windows | Start |
|---|---|---|
| `exfat/tests/exfat_test.cpp` and `fat/tests/fat_test.cpp` | 83 | `:35`, `:33` |
| `exfat/exfat.hpp` and `fat/fat.hpp` | 79 | `:286`, `:290` |
| `platforms/mps2-an505/demo/constrained_demo.cpp` and `riscv32-virt/demo/constrained_demo.cpp` | 65 | `:88`, `:107` (82 of 89 lines) |
| `hal/cadence/tests/gem_test.cpp` and `hal/e1000/tests/e1000_test.cpp` | 53 | `:45`, `:51` |
| `platform/i2c/sim.hpp` and `platform/spi/sim.hpp` | 43 | `:95`, `:106` |
| `examples/web-app/kernel.cpp` and `uefi.cpp` | 41 | `:48`, `:73` |
| `hal/cadence/gem.hpp` and `hal/e1000/nic.hpp` | 36 | `:567`, `:337` |
| `platforms/mps2-an505/src/runtime.cpp` and `riscv32-virt/src/runtime.cpp` | 29 | 71 of 72 lines |
| `hal/aarch64/src/console.cpp` and `hal/x86_64/src/console.cpp` | 22 | `:11`, `:12` |
| `hal/nvme/nvme.hpp` and `hal/virtio/blk.hpp` | 16 | `:318`, `:140` |
| `hal/lan95xx/lan95xx.hpp` and `platform/usb/cdc_ecm.hpp` | 17 | `:258`, `:111` |

The scan misses clones with renamed identifiers, so the true figure is higher. Free
functions defined under one name in several components give a second view:

- Non-test code: `write` (10 components), `print`, `parse`, `finish` (8), `format` (7),
  `cancel_before`, `cancel_now`, `default_frames` (6), `start_cores`,
  `vtr_panic_handler`, `disable_interrupts`, `app_main` (5), and `memcpy`, `memmove`,
  `memset`, `memcmp`, `strlen`, `__cxa_pure_virtual` (4 each: one copy per freestanding
  platform).
- Tests: `run` (13 components, 16 files), `drive` (10), `dev`, `contract` (8),
  `request`, `filled`, `pattern`, `loop`, `check`, `d` (6), `read_all`, `settle`, `s`,
  `in` (5), `hex`, `drain` (4).

One- and two-letter helper names (`d`, `s`, `in`) in six test suites cannot be searched
for.

## 2.5 Tests and commits

- 3,475 `TEST_CASE`s. Their names average 66 characters and only 10 are under 25: test
  names are sentences that state the behaviour. 23 names cite a review id.
- 905 non-merge commits: 98% have an `area:` subject prefix, 88% have a body, and 28% have
  a subject over 72 characters.
- The files touched by the most commits are the shared indexes, not code: `PLAN.md`
  (111 commits), `design/decisions/README.md` (68), the root `CMakeLists.txt` (55),
  `CLAUDE.md` (48), `libraries/README.md` (43), `examples/web-app/CMakeLists.txt` (43),
  `research/protocols/standards.md` (42), `cmake/registry.json` (41). Every parallel
  worker edits them, so they are where merges conflict.

## 2.6 What past sessions did

150 transcripts (21 lead sessions, 129 sub-agents), 95,387 tool calls. Detail is in
[chapter 8](08-sessions.md); the headline numbers:

| Tool | Calls | Errors | Text returned |
|---|---|---|---|
| Bash | 47,962 | 849 (1.8%) | 40.7 MB |
| Edit | 35,248 | 156 (0.4%) | 2.5 MB |
| Read | 7,629 | 16 (0.2%) | 36.5 MB |
| Write | 3,383 | 21 (0.6%) | 0.5 MB |
| Other tools | 1,165 | 18 | under 5 MB |

- Within Bash: 13,207 `grep` commands, 6,770 `sed` (4,492 of them `sed -n` to print a
  line range), 3,120 `cat`, 465 `check.py list`. The dedicated Grep and Glob tools were
  never called.
- A lead session makes a median 20 tool calls before its first edit, reads 24 distinct
  files and runs 91 searches. A sub-agent makes 46 calls before its first edit.
- The files read most: `examples/web-app/sim.cpp` (130 reads, none whole),
  `netstack/tests/ipv6_test.cpp` (96), `plan/phase-13b-emulated-devices.md` (94),
  `tcp/src/tcp.cpp` (91), `net/stack.hpp` (79), `http/server.hpp` (64),
  `tls/connection.hpp` (57), `tools/check.py` (57), `PLAN.md` (50),
  `examples/web-app/CMakeLists.txt` (44), `plan/rules.md` (40), the `new-library` skill
  (36, 22 of them whole).

## 2.7 Method and error

- **Comment coverage** (`doccov.py`): a brace-stack scan of each file that classifies
  each `{` as namespace, class, enum or body, and records declarations at namespace and
  class scope. A declaration is documented if the nearest non-blank line above it (past
  `template<>`, attributes and `requires`) is a comment, or its first line has a trailing
  `//`. Known errors: a comment that covers a group of declarations is credited to the
  first only; macros that expand to declarations are missed; a multi-line declarator can
  be misread. A hand check of 50 random results from public headers (25 called
  documented, 25 called undocumented) found 47 right. All three errors were on the
  undocumented side: two declarations covered by a group comment and one constructor
  initializer read as a function. So the scan under-counts documentation by a few
  points and does not over-count it.
- **Comment content** (`measure.py`): regular expressions over comment text.
  "Names a specification" matches `RFC`, section numbers and standards bodies and
  over-counts dotted numbers.
- **Clones** (`clones.py`): MD5 of eight consecutive normalized lines (whitespace and
  comments removed, lines under six characters dropped), windows of at least 200
  characters.
- **Transcripts** (`sessstats.py`, `sessday.py`): every `tool_use` and `tool_result` in
  `~/.claude/projects/-home-cory-src-vtr/`, sub-agents included. Bash commands are
  classified by their first word after `cd X &&`.
- The scripts are not in the repository (the review changes nothing but its report).
  [Chapter 12](12-recommendations.md) (E1) proposes promoting the coverage, clone and
  document-growth scans to `tools/`.
