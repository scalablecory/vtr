# Self-review: the general heap's foundation (13i, batch 1)

## Header

- Date: 2026-12-22. Task: decision record 0205, the memory-provider contract, and the
  footprint gate with the component's first code.
- Plan items: `plan/phase-13i-general-heap.md`, "Decision record" and "Memory-provider
  contract" (ticked), "Footprint gate first" (open, its page part ticked).
- Branch: `gheap`, on the Windows PC. Reviewed off main at 3a7de7fe2; the benchmark fix
  8ee3a68e8 came after. Not merged: the Linux lead does that.
- Lead's notes: no defects found in the record, the providers, the contract suite or the
  page. It asked whether the one-core benchmark numbers were real; they were not.

## Process

- The order was right: the record first, then the contract, then the gate. The gate, run
  at the page's first build, found a store of null left in the single-core allocate
  (`free_ = remote_.take()`), 4 bytes with Clang and 16 with GCC.
- Wrong: I asked for a measuring window without reading the benchmark's disassembly. Plain
  and hardened pages both read 0.7 ns. A quiet window was spent on numbers nobody can use.
- Wrong: the paging contract first ran on linux-gcc and linux-clang only. linux-asan
  failed twice on it afterwards.
- The probe image should have come before the native design was called finished. Its first
  boot failed on every platform (below).

## Inefficiency

- `ci.sh deps` takes about 85 s on this PC and every gate runs it: seven gates and one
  separate run spent about 11 minutes on it, on the same tree.
- One footprint command was refused by the shell-edit hook, for a `$VAR` in the redirect's
  path. This agent file says so; I had not kept to it.
- I named `gheap_example` as a ctest test; it is `gheap_example_runs`. That cost a round
  of configuring four presets.

## Rework

- `mapped_provider` did not pass on its inner provider's `chunk_size()`, so the contract
  returned a run in 4 KiB pieces to a provider of 2 MiB chunks, which panicked. The host
  test had no provider whose chunk is larger than its page. It has one now.
- The contract on `pages_provider` under AddressSanitizer: runs are `operator new` blocks
  there, so they cannot go back in pieces, and the impossible request aborts. That case is
  compiled out under sanitizers.
- Mutations: one did not build (an unused parameter), one survived because the scripted
  kernel always left the spare huge page before the run and never after it, and one entry
  went stale when I reindented its line.
- The gate's hand-written reference first had another shape than the page's code, and
  differed by a few bytes for that alone. It now has the same form.
- The threaded page test counted on the freeing threads keeping up, and failed once under
  linux-asan. Each thread now gets a fixed share.
- The release check wants a hazard's title word for word, on one line, in the CHANGELOG:
  two failed runs.
- The benchmark, as above.

## The work product

- A refining concept and an adapter kept `provider.hpp` and the page heaps unedited, so
  `hello_web` stayed at +0 bytes. I would do that again.
- `paging_contract` is in the same header as `provider_contract`. Fine at this size.
- `block_page` takes the blocks' address at each allocate to stay at 32 bytes. The heap
  may prefer to compute it from the descriptor's place; decide then.
- What `hugetlb_provider` does on a real reserved pool has not been seen.

## Scripts and tools

- `check.py gate aarch64-kernel` cannot pass. `gate_binary` in `tools/check.py` takes the
  first argument under the component's build directory as the test's binary. For 36 tests
  of other components that is this board's `raspi3b.dtb` or `zcu102.dtb`, so the gate asks
  ninja for a target `raspi3b`. Two of them are `rpi_3b_sd_qemu`
  (`platforms/rpi-3b/CMakeLists.txt`) and `clock_contract_qemu` (the root
  `CMakeLists.txt`); this branch changes neither file, nor `tools/check.py`. A likely fix
  is to exclude `.dtb` beside `.a`, `.o` and `.obj`; the labelled tests need a look too,
  since their label would then be joined to the component's directory.
- `ci.sh deps` goes to the network on this PC. Ubuntu sets `DEBUGINFOD_URLS`, so
  `llvm-symbolizer-20` asks `debuginfod.ubuntu.com` about every ELF it is given, the
  fixtures of `tools/tests/test_symbolize.py` and `test_trace_names.py` included. The
  server was slow during the closing run, which passed after 913 s; I saw its symbolizer
  waiting on that socket. With the variable unset, the whole run took 74 s.
- `tools/decisions.py governs --write` rewrote the Governs lines of 27 records I had not
  touched. It should take a record's number, or list what it would change first.
- `footprint.py`'s `ATOMIC_INSN` has no RISC-V instructions, so an atomics gate on RV32
  could not see one.
- A benchmark check would have saved the wasted window: print each `BENCHMARK` body's
  loop, demangled names cut, for one binary. I filtered `llvm-objdump` by hand twice.

## Instructions

- The brief named the texts to change for decision 6 and left out `ARCHITECTURE.md`, which
  contradicted it. `.claude/README.md:73` still says "Freestanding: no heap, OS threads,
  hosted static init"; this task may not edit it.
- `.claude/rules/tests.md`, "Benchmarks", says how to size a run, not that a benchmark's
  loop must be read before its numbers are taken.

## For the merge

- A trial merge of `gheap` with `hyperv` by the PC's lead conflicts in `PLAN.md`,
  `design/decisions/README.md` and `platforms/x86_64-uefi/CHANGELOG.md`. Both sides' lines
  stay; the first two are generated, so regenerate them.
- `PLAN.md`'s status row for 13i still says "Not started".

## For batch 2's brief

What the heap's worker needs that record 0205 and the README do not say:

- `remote_list::push` takes one block. The sender's chain (0205 item 3) needs a push of a
  first and a last link, with the last one encoded against the head.
- Nothing tells the owner that a page emptied through remote frees: `used()` falls only
  when the owner takes the list, which happens only on an allocate with both own lists
  empty. Retiring pages needs a call that takes it at other times.
- `heap_id` is a plain value passed in. Adoption changes a segment's owner while other
  threads compare it, so the field in the segment must be atomic in the concurrent build,
  and absent in the single-core one.
- In the single-core build a member that only ever holds null still costs its store.
  Extend the gate's reference in the same form as the code, or sizes differ for no reason.
- `mmap_provider::page_sizes` and `allocate_huge` read `/sys` at each call: ask once.
- Under sanitizers the system pages give whole runs only, and a request over ASan's limit
  aborts instead of failing.
- Natively `decommit` returns false, so the purge must not count those bytes as returned,
  or try them again on each pass.
- This PC has transparent huge pages at `madvise` and no reserved pool.

## Recommendations

- code: exclude `.dtb` in `gate_binary`, with a case in `tools/tests/test_check_gate.py`.
- script: run `llvm-symbolizer` without `DEBUGINFOD_URLS` in
  `tools/symbolize/symbolize.py` and any other tool that starts it, with a test that the
  child does not get the variable.
- script: `decisions.py governs --write NNNN`, one record at a time.
- script: RISC-V's `amo*`, `lr` and `sc` in `footprint.py`, then register
  `gheap_page_footprint` on qemu-riscv32.
- script: a short listing of a benchmark's measured loops.
- rule (`tests.md`, "Benchmarks"): before asking for a window, read the loop's
  disassembly; two cases that should differ and read the same are a sign of folding.
- rule (`tests.md`): a contract suite for a provider also runs over one whose chunk is
  larger than its page, and on linux-asan at its first build.
- `.claude/README.md:73`: name the heap as `CLAUDE.md` now does.
