# Self-review: the Hyper-V composition, and its first traffic on a real host

## Header

- Date: 2026-12-22. Task: batch 6 of phase 13g (M9): `platforms/hyperv-x86_64`, its twin
  `m1_sim_hyperv`, its footprint gates, decision 0207, and traffic on a real Hyper-V.
- Plan item: `plan/phase-13g-virtual-machines.md`, "A `hyperv-x86_64` composition".
- Branch: `hyperv`, accepted by the PC's lead at d9a3370d9, not merged into main when this was
  written. The lead ran the board's gate, docs_check and deps, and booted the image on the
  real host with three pages fetched. Two things came back: the console that nobody empties
  has to be fixed, not only listed, and my evidence said more than it showed (below).

## Process

- The twin before the image was the right order: each end of the adapter was a case in ctest
  before the image existed, and none of them had to be changed for the real host.
- The whole composition, some 40 files, lay uncommitted until the real host had served it.
  The work was split into commits by path afterwards. It should have been two commits
  earlier: the rename in the twins first, then the board as soon as `m1_hyperv` passed.
- `check.py gate NAME --only release,lint` is due after a component's first commit. I ran
  it at the end, inside the full gate. It wanted a benchmark, which was then designed and
  written in the closing hour, with no measurement window left for its numbers.
- The question "what if nobody reads the console" came from the lead's question about the
  out-of-band channel, after I had called the image finished. The rule that a console never
  blocks the executor is in `.claude/rules/compositions.md`, which I had read before the
  design. I took the other boards' console as given.

## Inefficiency

- The closing checks ran twice: the first board gate failed on the release step after 129 s,
  and everything after it had to be looked at again for what the fix touched.
- `m1_hyperv_idle` took 63.5 s, over the limit of a minute, and was written, run and then
  removed. Its time was known from the shape of the test (a dump each 30 s, two of them).
- Load on the real host ran twice, because the image had no counters for the bus: "withheld
  pages" and "unexpected" were asked for by the brief, and I looked for them only when the
  first run was over.

## Rework

- **The wait before a reset polled a stack that may not exist.** With the channel kept at
  boot, `end_of` dereferenced a stack that was never built. I found it by reading the file
  for another reason. No test could: `hyperv.cpp` is compiled for the image only, and QEMU
  has no adapter that ends. The cause is the split itself (below).
- **"Right to the byte" in both directions** was written of a transfer whose received half was
  only counted. The script compares chargen's content, and the image counts what discard
  gets. I carried the stronger word from one direction to both, into decision 0207 and the
  plan. The lead found it.
- **Mutants:** two of the first 26 survived. One showed a guard that did nothing (removed),
  one a weak test. A third did not compile. One that I had marked as expected to survive
  could be killed by a better test, so the mark was an excuse.
- **traffic.py** first reported a wrong discard: curl's `%{size_request}` includes the body
  already. One request of a known size first would have shown it.
- **Decision 0207's draft** had virtio-net's cost left open until it was measured by taking
  the path out, which took two minutes and should have come before the choice.

## The work product

- `hyperv.cpp` holds the one piece of policy that no test runs: which end leads to which
  message, wait and reset. The parts are in `hyperv_app.hpp` and tested in the twin; the
  sequence is not. It belongs in the header as a function that takes the reset as a
  parameter, so that the twin runs it. Worth doing now (batch 7).
- `env`, `build_stack` and virtio's counters are copied from `rpi_app.hpp` and `uefi.cpp`, with
  comments that name each other. A third copy should not be made; `platforms/web-host` is
  their place, once its owner's batches are through.
- One minute for a replaced adapter is the price of one rule for all resets. It is simple,
  and for the most common cause it buys nothing.
- One image with two devices held up. ctest boots the image that ships.

## Scripts and tools

- `traffic.py` was run five times from the scratchpad. It belongs in `tools/hyperv/` with its
  bounds as tested functions.
- I wrote `close.sh`, a list of checks that goes on after a failure and prints a line each,
  for the third time. `check.py close NAME... --qemu PRESET` could be that.
- `readme_image.py measure --build --check` fails for a drift that another file's owner has to
  settle. It says neither which commit caused it nor that this branch did not touch it.
- `mutate.py --append-to` drops an entry's `preset`, so QEMU entries are written by hand.

## Instructions

- `.claude/rules/cmake.md` and the `add-board` skill do not say that the release step finds
  image names by reading `NAME x` in the CMake file, so a `foreach` over images fails it.
- The worker file says "the lead reads only your final message" and to wait for completion
  notices by ending the turn. In this harness ending the turn forces a hand-back, so waits
  have to be foreground loops.
- The brief's list for the traffic run (both ways, digest or length, counters afterwards) was
  exact, and it named the two counters that my image lacked. I read it as a list for the
  script and not as one for the image.

## Recommendations

- skill (`add-board`): the release step wants a `*_bench` image and literal image names; run
  `gate NAME --only release,lint` when the board first builds.
- skill (`add-board`): policy in an image's entry file (what ends the image, what resets it)
  goes into a function that the twin calls, with the machine's act as a parameter.
- rule (`compositions.md`): the console rule also binds `platform::print`. A board says what
  its console does when nobody empties it.
- rule (`plan/rules.md`, "What implemented means"): a claim about data names what was
  compared: content, digest or length, for each direction.
- script: `mutate.py --append-to` keeps `-p` as the entry's `preset`.
- code: the console's bound, the policy function and `traffic.py`, all in batch 7.
