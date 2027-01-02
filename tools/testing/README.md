# testing

The in-tree test harness (decision 0008): `TEST_CASE`, `CHECK`, `CHECK_EQ`, `REQUIRE` and
`SKIP`. A binary that runs no case fails, and a skip is reported apart from a pass. Tests
are registered with `vtr_test` (`cmake/`); run them through `tools/check.py test`.

## Files

- `include/vtr/testing/testing.hpp`: the macros, the test registry (`register_test`,
  `run_all`), failure reporting and `exit_status`. No hosted dependency, so a
  freestanding image can run the same tests with its own output.
- `include/vtr/testing/panics.hpp`: `panics(f)`, whether a call aborts, `panics_with(f)`,
  the same with what it wrote to stderr, `panics_saying(text, f)`, whether it aborts and
  wrote that text, and `holds_in_child(f)`, whether a call that may
  crash (a use-after-free repro) or, given a limit, spin returns true, each run in a child
  process without a core dump (hosted only; `core_test` tests the limit). On Linux the
  child is also not dumpable, so a core pattern that pipes to a collector (which ignores
  the zero limit) is not run either.
- `include/vtr/testing/reserved_addresses.hpp`, `src/reserved_addresses.cpp`: addresses
  with no memory behind them, for spans too large to allocate (`buffer_test`, `tcp_test`).
- `include/vtr/testing/error_texts.hpp`: `error_text_fault(first, last)`, what is wrong with
  the texts that `describe` gives an error enumeration's values (tested by
  `testing_error_texts_test`).
- `include/vtr/testing/own_stack.hpp`: `own_stack`, a stack a call runs on that is searched
  afterwards for copies of a secret (Linux without a sanitizer; tested by
  `testing_own_stack_test`, used by `crypto_aes_gcm_test` and `crypto_ecdsa_stack_test`).
- `include/vtr/testing/cpu_aes.hpp`: `cpu_aes<crypto::cpu_features>()`, what the processor
  here has for AES-GCM, asked by CPUID itself so that it links for Windows too (used by
  `crypto_aes_gcm_test`, and by benchmarks and fuzz targets of `crypto`, `tls` and
  `quic`).
- `include/vtr/testing/much_faster.hpp`: `much_faster(quick, slow)`, whether one call takes
  less than a third of another's time, for a test that an answer is kept and not asked for
  again (used by `net_linux_test`, `net_windows_test` and `hyperv_board_test`).
- `src/child_posix.cpp`, `src/child_windows.cpp`, `src/child_windows.hpp`: that child, by
  `fork` and on Windows by starting the program again (decision 0210 item 6). There a case
  that takes other steps the second time fails the program; on its way there the child
  prints nothing of a check that fails, which the parent has reported. A program that an
  uncaught exception ends names it, which Microsoft's runtime does not
  (`tests/child_steps_windows.cpp`).
- `src/child.hpp`: what the child tells the harness first. In a run of `sim::search` a
  check that fails in the child is the child's, not a rule of the run
  (`simulation_asked_test`).
- `tests/child_test.cpp`: `panics_with`'s text is the child's own, without the line QEMU
  user mode adds to the stderr of an emulated process that aborts, and `panics_saying`
  asks for an abort and for the text (`testing_child_test`, POSIX only;
  `src/child_posix.cpp`'s `drop_emulator_line`). Its mutations: `tests/mutations.json`.
- `tests/catch_on_stack_windows.py`: the Windows preset's compiler plugin and the guard in
  `vtr/core/panic.hpp` (decision 0210 item 9). Its mutations: `tests/mutations.json`.
- `include/vtr/testing/model.hpp`: a model checker for cross-core algorithms, which runs a
  small scenario once for each order its threads' atomic operations can take; its header
  says what it covers (hosted only; tested by `sync_model_test` in `libraries/core/sync`).
- `include/vtr/testing/model_scheduler.hpp`: its search over schedules, on fibers.
- `src/model_switch.cpp`: the fibers' context switch on x86-64 and AArch64, registers
  only (ucontext's swapcontext also sets the signal mask, a system call at every step).
- `src/testing.cpp`: the registry, output, failure counting, filtering and sharding of
  `run_all`, and the exit status (all skipped maps to ctest's skip code). In a run of
  `sim::search` (`libraries/io/simulation`), which is on a thread of its own, a check that
  fails, a `REQUIRE` or a `SKIP` is a broken rule of that run: `takes_checks`, which both
  define with the same lines (tested by `simulation_search_test`).
- `src/main.cpp`: the hosted `main`: line-buffered stdout (unbuffered on Windows), then a
  case-name filter, `--list` and `--shard=K/N`.
- `src/fuzz_replay.cpp`: a `main` that replays every file in the given directories
  through `LLVMFuzzerTestOneInput`, so fuzz corpora run as ordinary tests in non-fuzz
  builds, then a fixed set of edge inputs; its last line counts the corpus files and the
  edge inputs apart, and a path that does not exist or a directory holding no file fails
  the run (tests `tools/tests/test_fuzz_replay.py`, mutations
  `tools/tests/fuzz_replay_mutations.json`).
