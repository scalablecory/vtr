# 3. Organization: is the code well organized?

**Short answer.** The skeleton is very good and it is enforced by tools. What an agent
pays for is the layer above the skeleton: the maps that say what is where have fallen
behind the tree, several names mean two things, and three kinds of knowledge (how a
composition is wired, how the build helpers work, which matrix row a line of code
answers to) have no map at all.

Evidence for each finding is in the area notes under [`areas/`](areas/), cited as
"notes 6, finding 8".

## What works and should be kept

- **One shape for every component.** `libraries/<area>/<name>/` or `hal/<name>/`, each
  with `include/vtr/<name>/`, `src/`, `tests/`, `fuzz/`, `benchmarks/`, `examples/`,
  a README and a CHANGELOG. A component learned once teaches the other 105 (98 under
  `libraries/` and `hal/`, 8 under `platforms/`). Every
  reviewer started from this without help.
- **The dependency rules are executable.** `tools/check-deps` refuses a platform import
  in portable code and an OS header outside `hal/`. An agent cannot break the layering
  by accident, and it does not need to be told the rule to be held to it.
- **One registry.** `cmake/registry.json` is read by CMake and by the Python tools, so
  the list of components exists once.
- **`tools/check.py list`** resolves a word to a component, test, test case or header.
- **Sources split along stated seams.** `tcp` (five source files, each test file mapped
  in a header comment), `http2/src` (each file names its siblings) and
  `examples/web-app/sim/` were all split since the last survey, and each split left a
  file that says where the rest went. These are the model
  ([notes 2](areas/02-net-lower.md), summary; [notes 3](areas/03-net-app.md), exemplar 2).
- **Small files.** 86% of source files are under 500 lines.

## Findings

### AW-1. The index READMEs lag the tree (high)

The maps an agent reads first are wrong in ways that hide whole components:

| Map | What it gets wrong |
|---|---|
| `hal/README.md` | No row for `lan95xx` or `sdhci`. Its "Planned" table lists `rp2350`, `sd` and physical Ethernet NICs, which exist. |
| `libraries/README.md` | No `dhcp6` or `dns` in the `net/` row. "Planned libraries" is mostly libraries that exist; its opening sentence says directories exist "only for a few early libraries". |
| `platforms/README.md` | No `rp2350-gpsdo-hat`. Future rows are spelled `rpi-zero2w` and `rpi3b` beside the real `rpi-zero-2w` and `rpi-3b`. |
| `examples/README.md` | No `examples/https`. Describes the web app as "three composition roots"; there are six entry files and nine or more images. |
| `tests/README.md` | Points at `examples/web-app/sim.cpp`, which is now the directory `sim/`. |
| `benchmarks/README.md`, `cmake/README.md` | Describe contents that are elsewhere. |

([notes 6](areas/06-platform-hal.md), finding 8; [notes 7](areas/07-composition-build.md),
finding 10 and its table of 18 stale lines; [notes 8](areas/08-docs-plan.md), finding 4.)
Six components are in no table: `dhcp6`, `dns`, `lan95xx`, `sdhci`,
`rp2350-gpsdo-hat` and `examples/https`.

These files are edited by hand by whoever adds a component, in the same commit as a
dozen other things, and nothing checks them. `libraries/README.md` is one of the eight
most-changed files in the repository and is still wrong.

*Recommendation.* Two steps. First a check: `tools/ci.sh deps` fails when a directory
under `hal/`, `libraries/<area>/`, `platforms/` or `examples/` has no row in its parent
README (B1). Delete the "Planned" tables: the plan is in `PLAN.md`, and a second copy
only rots (A8). Later, generate the rows (name, path, one-line summary) from the
registry and a `Summary:` line in each component README (B10), which also removes
these files as a merge hotspot (AW-32). The prose around the rows stays hand-written.

### AW-2. `## Files` exists for a third of the components and is not checked against the directory (medium)

38 of 106 component READMEs have the section the 2026-12-11 review asked for. The rule
applies to a component with more than three files; 19 components over that threshold
still lack one, the largest first: `crypto` (39 files),
`async-io` (22), `netstack` (22), `quic` (22), `tls` (15), `http2` (13), `stability`
(12), `http` (11). Those are the components where it matters. Where the section
exists it already drifts: `gpsdo`'s lists seven of eight headers and omits the 538-line
`capture.hpp` ([notes 5](areas/05-time-media.md), finding 10). Where a README lists
public headers under "API", `detail/` and `src/` stay unmapped: nothing in `crypto`'s
README says that ECDSA, ECDH and the DER codec are in `detail/ec.hpp`
([notes 4](areas/04-security-storage.md), finding 10).

*Recommendation.* Write the 19 (D17), and make the release check compare the section
with the directory in both directions: a file not listed, a listed file that does not
exist (B2). Include `detail/` and `src/`. The `FILES_PENDING` list in
`check_release.py` exempts 33 names (platforms among them, and two, `cadence` and
`gpsdo`, that have since gained the section); make it a ratchet that may only shrink, with a date by which it is empty.

### AW-3. Three maps are missing altogether (high)

1. **What differs between the builds of the web app.** The M1/M4 application is built
   at least nine ways (Linux sockets, TAP, UEFI with three NICs, the GEM kernel image,
   three Pi images), each with a simulated twin. Which driver, entropy source, pool
   sizes and link-change path each uses is spread over the entry file, `native.hpp`, the
   CMake that sets its macros and 70 lines of README prose. No table says it
   ([notes 7](areas/07-composition-build.md), finding 1). This is why
   `examples/web-app/CMakeLists.txt` was read 44 times and `uefi.cpp` 31.
2. **Which component drives which device.** "Where is the PL011 driver?" has no index.
   `hal/bcm2835/README.md` sends the reader to `hal/aarch64` for the PL011 and the GIC;
   they are in `hal/arm`. "Which SPI abstraction does a new sensor driver use?" has three
   candidate answers (`serial-bus`, `spi`, `hal/rp2350/spi.hpp`) and no rule
   ([notes 6](areas/06-platform-hal.md), findings 8 and 9).
3. **How an area's libraries divide the work.** `libraries/media` has twelve libraries
   and no README. The boundaries between them ("control has no filter dependency") are
   in a 1,439-line plan document ([notes 5](areas/05-time-media.md), finding 11).

*Recommendation.* A build table at the top of `examples/web-app/README.md` (target, entry
file, CMake file, preset, macros, driver, entropy, twin, acceptance test). A
device-to-component table in `hal/README.md`. A short `README.md` in each area
directory with the dependency graph, one line per library and the area's shared
conventions (C12). The research is clear that a hand-written, short map of things that
change rarely helps, and that a generated overview does not
([chapter 1](01-research.md), P6 and P19): write these by hand and keep them to a
screen. This does not conflict with generating the component rows of AW-1: a list of
what exists is data and should be generated; an explanation of how the parts divide
the work is prose and should be written.

### AW-4. The same kind of thing lives in two places (medium)

- **Board compositions.** The UEFI and GEM images of the web app are defined in
  `examples/web-app/CMakeLists.txt`; the Pi images in `platforms/rpi-*/CMakeLists.txt`.
  So `m1_footprint_kernel` sits beside `rpi_3b_footprint`, and a search for `m1_footprint_`
  misses the Pi gates. `platforms/rp2350-gpsdo-hat` holds 1,500 lines of application
  code under `platforms/`, where every other board composition keeps its code under
  `examples/` ([notes 7](areas/07-composition-build.md), findings 2 and 7).
- **Test doubles.** `usb`, `pci`, `gpio`, `spi`, `i2c`, `sd` ship theirs under
  `include/vtr/<name>/testing/`. The register models of `sdhci`, `ti`, `sciosense` and
  `arm` live in `tests/` and are reached from other components by an include path into
  that directory; `tls-stream` reaches into `tls/examples`; six network libraries
  include netstack's `tests/sim_network.hpp`
  ([notes 6](areas/06-platform-hal.md), finding 12; [notes 4](areas/04-security-storage.md),
  finding 9; [notes 3](areas/03-net-app.md), finding 9). A grep inside the owning
  component shows no outside user, so a change breaks something the agent could not see.
- **Simulated twins.** `sim.cpp`, a `sim/` directory, `tests/twin.hpp`, or
  `platforms/rpi-3b/sim_sd.cpp`, depending on who wrote it.

*Recommendation.* One rule for each, in the scoped rule files of
[chapter 9](09-rules-and-skills.md) (C2):

- **Board builds** (`compositions.md`): `platforms/<board>/CMakeLists.txt` defines every
  image, test and footprint gate for that board, and the application's source stays
  under `examples/<app>/`. The UEFI and GEM images move their CMake to their platform
  directories, and the application code of `rp2350-gpsdo-hat` moves to `examples/`
  (D8).
- **Test doubles** (`tests.md`): a fake or model used by a second component moves to
  `include/vtr/<name>/testing/` before the second use, and `check-deps` refuses an
  include path into another component's `tests/` (B8, D5).
- **Twins** (`compositions.md`): a composition's simulated twin is
  `examples/<app>/sim/`, as the web app's now is.

### AW-5. Names that collide or mean two things (medium)

Agents navigate by text search (13,207 greps in the transcripts), so a name that
returns two unrelated things costs a wrong turn every time.

| Name | Means |
|---|---|
| `pool_stats` | `vtr::pool_stats` (buffer pools) and `vtr::alloc::pool_stats`, different fields |
| "pool" | four unrelated families in `pools`, `allocators`, `coro` and `core-cache` |
| `address.hpp` | physical/bus/DMA addresses in `core`; IP and MAC addresses in `async-io` |
| `empty()` | "no storage" on `lease`; "size 0" on `basic_slice` |
| `secret` | `crypto::secret<N>` (copyable) and `tls::secret<H>` (move-only) |
| `lease` | a buffer lease (`vtr::lease`) and a DHCPv6 address lease (`dhcp6::lease`) in the same file |
| `hex()` | parses hex in `quic/tests`, formats hex in `http2/tests` |
| `host_dma` | six test fakes; `capacity` is a limit in five and a countdown in one |
| `min_mss`, namespace `v6` | two of each in `tcp` and `netstack` |
| `peer_mss()` | returns the effective send MSS, not the peer's |
| `time` | the library `core/time` and the area `libraries/time/` |
| `tests/test.cpp`, `benchmarks/bench.cpp` | ten of the twelve libraries in `libraries/media` each have one; a file name in a log does not identify the component |
| the web app | targets are `web_app_*`, tests are `m1_*`, the twin's namespace is `m1_sim` |
| one board | `rpi-zero-2w`, `zero_2w`, `ZERO_2W`, `zero2w`, `rpi-zero2w` |

(Notes [1](areas/01-core-io.md) finding 4, [2](areas/02-net-lower.md) finding 8,
[3](areas/03-net-app.md) finding 7, [4](areas/04-security-storage.md) finding 3,
[5](areas/05-time-media.md) finding 12, [6](areas/06-platform-hal.md) finding 1,
[7](areas/07-composition-build.md) finding 7.)

*Recommendation.* Rename the cheap ones (`buffer_pool_stats`, quic's `statistics()` to
`stats()`, the `test.cpp` and `bench.cpp` files, `peer_mss`) in the convention pass
(D12). For the rest, a "Not this: see X" line in both READMEs, collected in the "names
that differ" table of C12. A rule for new code, in the `new-library` skill (C4): before
naming a public type, run `tools/check.py list NAME`, and pick another name if it is
taken.

### AW-6. Where a name comes from is not visible (medium)

Four components (`buffer`, `core`, `coro`, `pools`) put about 45 names in plain `vtr`,
and only 4 of the 16 READMEs in `core` and `io` have a `Names:` line saying which
namespace the component uses. `when_all` is `vtr::when_all` and `when_any` is
`vtr::exec::when_any`. The area directory does not imply the layer: `core/sync` depends
on `io/executor`, and `core/core-cache` on `sync`
([notes 1](areas/01-core-io.md), finding 5).

*Recommendation.* Require the `Names:` line (directory, target, include path,
namespace) in every README through the release check (B5). Add one sentence to
`libraries/README.md` saying that an area is a topic and not a layer (C12). Moving
`sync` and `core-cache` to `io/` would make the directory tell the truth, and is the
owner's decision; this review does not recommend it before 1.0 planning.

### AW-7. The build helpers and test drivers have no reference (medium)

`cmake/README.md` is four lines. `vtr_library`'s six `KIND` values, the registry's
second vocabulary (`native` mixes three kinds), the `build-target:` ctest label that
`check.py` relies on, about ten cross-directory cache variables and the steps to add a
board are all learned by reading bodies and copying a neighbour. `HOSTED_ONLY` is
parsed and never used. `tools/test-runner/qemu_run.py` has no README, so its flags are
found in its `argparse` ([notes 7](areas/07-composition-build.md), finding 6). The
transcripts show the cost: `cmake/vtr.cmake` was printed with `sed -n` 87 times,
`tools/check.py` read 57 times, `qemu_run.py` 31.

*Recommendation.* Write `cmake/README.md` as the reference (every function, argument,
default and side effect; the KIND and registry tables; the labels; "to add a board, an
image, a QEMU test"). Add `tools/test-runner/README.md` (both C12). Delete
`HOSTED_ONLY` (D13).

### AW-8. Compliance matrices can be followed one way only (medium)

From a matrix row to the code and the test works, and `compliance.py check` verifies it.
From a line of code to the row that must change with it does not: no source file, test
or README in `tcp` or `netstack` names a matrix file, while `dhcp`, `dns`, `http`,
`mdns`, `ntp` and `quic` READMEs link theirs. The rows also went coarse when `tcp.cpp`
was split: sixteen rows of `rfc9293.md` cite `next_output`, which is now an 80-line
dispatcher, and the checker passes because the name still exists
([notes 2](areas/02-net-lower.md), finding 5).

*Recommendation.* Three parts:

- Each component README links its matrices, as a field the release check requires
  (B5). That gives the path from code to row.
- Re-point the sixteen `rfc9293.md` rows that cite `next_output` at the functions that
  now hold each rule (D21).
- A rule in `protocols.md` (C2): when a function a matrix cites is split or renamed,
  its rows are updated in the same commit. `compliance.py check` cannot tell a
  dispatcher from an implementation, so this stays a review question (C6), not a
  check.

## Verdict on the question

Well organized at the level of directories, dependencies and file sizes, and better
than at the last survey. Not yet well organized at the level of maps: the hand-kept
indexes are the weakest documents in the repository, and they are the first thing a new
session reads.
