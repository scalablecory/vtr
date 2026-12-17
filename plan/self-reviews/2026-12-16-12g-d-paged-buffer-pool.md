# Self-review: 12g (d), `paged_buffer_pool<A>`

- Date: 2026-12-16
- Task: phase 12g, "Pools draw pages on demand", item (d) (decision 0113 item 7)
- Branch: `worktree-agent-a94cc523e71cc4794`, last commit before this review `cd063be4`
- Merge: on main (the lead). Merge notes: no conflicts reported; the departure from the
  brief's tag API (records for large buffers' headers) accepted.

## Process

- I designed the whole pool (records, lists, the spare) before writing a line, which was
  right: the first build passed its 20 cases. But I settled the tag-API question in my
  head while reading `pages.hpp` and `chunk_heap.hpp`, and only said so in the report. A
  one-line `SendMessage` to the lead before the code ("the tag API cannot cover the
  sanitizer `pages`, `page_heap` or direct runs; I'll use records") would have cost
  nothing and made the acceptance certain instead of hoped for.
- The footprint diff ran at the first build, as the rules say, and it paid off at once:
  hello_minimal +267 symbols, driven by `_GLOBAL__sub_I_host.cpp` +538 from the inlined
  span constructor. Out of line it became -1,061. Without the early diff that would have
  shipped.
- I wrote the tests' panic cases with `vtr::testing::panics` and no early exit. The first
  mutation run (24 min) showed the double-release check "survived" because the pool's
  destructor panicked on the corrupted count anyway. `pools_test.cpp` already had the
  `survived()` pattern beside the file I was writing; copying it at the start would have
  saved the second full run.
- I ran linux-asan only inside the full gate, about an hour in. The slab-alignment test
  assumed the page heap's runs are aligned to their size, which ASan's `::operator new`
  `pages` is not. This was the same fact that decided against the tag API, so I knew it and
  still wrote a test that depended on it. Next time: a test that touches `alloc::pages`
  runs on linux-asan at its first build.

## Inefficiency

- Two full mutation runs, about 24 minutes each, with the machine otherwise idle for me (no
  source edits allowed while it ran). The second was needed because the oracle file changed
  for every entry. Running `--match` on the 4 survivors first, and the full spec once at the
  end, would have saved about 20 minutes. But `--since` and `--only` cannot tell that a
  shared oracle file changed in a way that matters only to some entries.
- `footprint.py diff --base main` on four images, one at a time, about 2 to 4 minutes each.
  For each I grepped `^sections|^symbols` out of a 40-line file. The base side rebuilt in
  1.8 s (cached), so almost all the time is the branch build.
- About ten minutes finding a 32-bit compile of the new header. `probe.py -p cortex-m`
  ignores the preset for compiling (it is hosted only), `-m32` has no multilib here, and the
  preset is `qemu-cortex-m`, not `cortex-m` as the agent file says. Then
  `vtr_freestanding_probe` turned out to be the right target.
- `insn.py --by-function` answered "is the fast path the same" in one run (acquire 25 and
  25). That was efficient.

## Rework

- The test's `l` local, the `s` locals in two functions and the parameter `p` all failed
  `short-name` at the first lint. That was one round, but the names rule is in `code.md`
  and I wrote them anyway.
- The `at < first` clause in the release check was redundant (unsigned wrap already puts
  `off` past every buffer). I found it while writing its mutation and removed it. The
  mutation list found a line no test could kill, as it should.
- The `small_count` decrement loop was unreachable. A Python sweep of every stride for both
  header sizes showed the estimate always fits and is short by one for 3 or 5 strides. I
  replaced the sweep with a `static_assert` that does the same at compile time.
- The CHANGELOG hazard line failed the release check because the name wrapped across two
  lines (`check_release` matches the lowercased entry, newline included). The cause was a
  checker that is sensitive to wrapping, plus my wrapping.
- The ASan alignment fix (above).
- The lead's merge: no fixes reported.

## The work product

**Why 2.35 KB against 0113 item 14's 600 bytes.** The estimate (written before the design)
counted "slab growth and give-back" by analogy with `page_heap::allocate_order` (462
bytes). Here is what it did not count, from `nm -S` on `pools_bench` (linux-clang):
- `take_slab` 1,011: it inlines `pages::allocate`, the chunk heap's `allocate_order` fast
  path, `take_record` (the record page's allocation and threading) and the loop that
  threads every buffer's node with its state pointer and context. The estimate had no
  record pages and no per-buffer context at all.
- `release` 446: two panic paths with their messages, the range and stride checks (a
  division and a modulo), both list moves, the spare decision for current and non-current
  slabs, and `give_slab` with `give_record` inlined.
- The constructor 302: `small_count`'s loop.
- `grow` 173 and the destructor 140.

The large-buffer path (records) is compiled into every instantiation, because the buffer
size is a run-time value. Roughly a third of the total is code a small-buffer pool never
runs. That is the part I would look at first.

**What I would change first in (f).**
1. Buffers whose stride is a power of two waste one buffer per slab: 31 of 32 for 2 KiB,
   15 of 16 for 4 KiB (the arena's page pool and the posted receive buffers are both such
   sizes), because the header takes the first 64 bytes. That is 3 to 6% of every slab.
   Give page-multiple strides the record form too (header in a record, slab exactly
   `count * stride`), or make the slab `slab_bytes + page` and let the header page carry
   the records. Measure hello_web's committed memory under load before and after.
2. Split the record path out of `take_slab` and `give_slab` into out-of-line members called
   only when `large()`, so a host's small pools inline less. Measure with
   `footprint.py diff --symbols` on hello_web once (f) instantiates the pools: that is the
   first time the paged code reaches an image, and the 2.35 KB figure is from a hosted
   benchmark.
3. Decide each host pool's buffer size from the measured peak (`code.md`), because the
   slab count per size now sets the idle footprint (one current slab and one spare per
   pool: about 128 KiB a pool at 2 KiB buffers).

**Other shape notes.**
- The base pool's two function pointers cost 16 bytes in every pool object (.data +128 on
  hello_web). One pointer to a static ops table would halve it, at the cost of a branch on
  the acquire path. Not worth doing now.
- `owns()` hiding through a `buffer_pool&` (false for paged buffers) is a wart. Nothing
  outside tests uses `owns`, so removing it from the base in a later sweep is cleaner than
  documenting it.
- The test file is 470 lines with 22 cases. The counting allocator (`ledger`, `counting`)
  will be wanted by (e)'s and (f)'s tests. It should move to
  `include/vtr/pools/testing/` before the second user, as `tests.md` says.

## Scripts and tools

- **`footprint.py diff --summary`** (already proposed by the (i3) self-review): I grepped
  `^sections|^symbols` four times. A multi-target form (`diff --base main hello_web
  hello_minimal -p kvm-x86_64 -p qemu-aarch64 --summary`) printing an 8-line table would
  have replaced four commands and four greps.
- **`probe.py -p PRESET` for cross presets**: compile (no link) a scratch file with a cross
  preset's toolchain and flags, `--syntax-only`. Today `-p` only picks where `--link` finds
  libraries, so the probe is silently hosted. That cost me two failed attempts.
- **`mutate.py --survivors-of RUNLOG`**: rerun only the entries a previous run left
  unkilled (plus those whose oracle changed). This would have cut the second 24-minute
  run to about 5 minutes.
- **`insn.py`** worked well. A `--base` that takes a git revision and builds it (like
  `footprint.py`) would save the manual `cp` of the old binary I did before editing.

## Instructions

- The agent file: "A header every build includes is also built on a 32-bit preset
  (`cortex-m`, `rv32`)". The preset names are `qemu-cortex-m` and `qemu-riscv32`, and the
  file does not say which target compiles headers there. Name `vtr_freestanding_probe`
  (and say a new public header gets an instantiation in `tests/freestanding/probe.cpp`).
- The brief: "Run the footprint diff at the first build: an image that links the page heap
  and the pools". No image can link the new pool in (d), because its first user is (f).
  The diff then measures only the base pool's change. The brief could say so, and ask for
  the paged pool's own size from a hosted binary (`nm -S`).
- The brief: "expect +0 there" for hello_minimal. The design 0113 accepted (D2: two
  function pointers in the base) cannot be +0 in .data. The brief and 0113 item 14 should
  state that cost.
- `tests.md` describes a panic test's early exit ("calls survived() right after the step")
  only by the example in `pools_test.cpp`. `vtr/testing/panics.hpp` says "a child that
  returns from it exits 0", which reads as enough and is not when a destructor panics
  later. That header's comment should say to end the child right after the step.
- The agent file: "while a build or gate runs, edit only Markdown". JSON mutation specs and
  scratch files are not built either. A line saying "or files no build reads" would have
  let me write `mutations.json` during the footprint builds without wondering.

## Recommendations

- [script] `footprint.py diff` over several targets and presets with a `--summary` table.
- [script] `probe.py -p` compiles with the cross preset's toolchain (syntax only).
- [script] `mutate.py --survivors-of` a previous run's log.
- [agent] Correct the 32-bit preset names, name `vtr_freestanding_probe` as the compile
  check, and have a new public header added to `tests/freestanding/probe.cpp`.
- [rule] `tests.md`: a test touching `alloc::pages` runs on linux-asan at its first build
  (the pages there are `::operator new`, page aligned only).
- [code] `vtr/testing/panics.hpp`: say in its comment to end the child right after the
  step under test, or add the `survived()` helper there so tests stop copying it.
- [prompt] When an item's first user is a later item, the brief asks for the new code's
  size from a hosted binary as well as the image diff.
- [code] For (f): records for page-multiple strides too, the record path out of line, and
  the counting allocator moved to `pools/testing/`.
- [agent] Before departing from a brief's decision, message the lead with the reason, then
  proceed.
