# throw-trace: what each test shows

- `throw_trace_print_test` (20 cases): the text of `print` for a `std::exception`, for any
  other type, for causes (and more than eight), for tasks that waited, for a stack deeper
  than a trace, for no exception and for one never thrown; a text with control characters,
  an empty one and one too long; a callable that throws; the lines on standard error. And
  `print_uncaught` in child processes: a `noexcept` function, a thread, a detached task, a
  handler set before, an end without an exception, an exception already handled, and a
  program that does not ask. linux-gcc, linux-clang, linux-asan, windows-clang.
- `throw_trace_lines_test` (8 cases) on the table `trace_names.py --fixture-lines` writes:
  each call's file, line and inlined functions; an address that is no call's; a cut name;
  bytes that are no table, and every byte of one damaged in turn. `throw_trace_lines_fuzz`
  with its seeds.
- `throw_print_detached_qemu`, `throw_print_terminate_qemu`
  (`tests/freestanding/throw_print.cpp`): `print` on a board's console, with every
  exception slot taken too, and what `print_uncaught` adds before the panic. The UEFI
  presets name functions, files and lines; the others print addresses.
- `throw_trace_test` (17 cases): a raise through two named functions, an application's own
  throw, `std::vector::at`'s throw from the standard library, a catch of a base at another
  address, truncation at 16, `throw;` and a copied `exception_ptr` rethrown (the original
  throw's trace), a caught exception replaced by another (the replacement's), a newer
  throw caught inside a catch, `make_exception_ptr` (none, at a reused address), a
  retained record, four exceptions across eight later throws, a thousand held at once each
  with its trace, the trace of what an `exception_ptr` holds, null destructors, a
  reentrant original destructor, the counter. linux-gcc, linux-clang (optimized),
  linux-asan, windows-clang; on Linux the standard library's throw is libstdc++.so's own,
  reached by interposition.
- `throw_trace_awaited_test` (7 cases): the chain from three awaits deep, innermost first,
  ending at the detached starter, or at the top task when it is resumed by its handle; a
  `when_all` child's through the runner to the awaiting task; a `task_scope` child's up to
  its starter, kept through join's rethrow, without the joining task; none for a throw
  caught where it was thrown; exactly sixteen kept whole, a longer chain cut and said so.
  linux-gcc, linux-clang and windows-clang (each frame read as the walk reads it, elided
  or not).
- `throw_trace_image_test` (4 cases): actual image capture and slot accessor sources over
  two portable runtime pools, with a stand-in platform index and final throw handoff.
  Identical slot indices on distinct cores keep independent records; a record keeps the
  first chain of awaiting tasks it is given, and that it was cut; dependents name their
  primary; foreign-core access and an invalid platform index panic. This complements the
  five real image profiles and preserves core locality.
- `throw_trace_causes_test` (11 cases): two wraps give three exceptions, each with its own
  trace (the cause's deeper); a cause found twice is one object, whole after the call,
  also where the `std::exception` is not at its start or is a virtual base, or a copy of
  the cause would throw; none outside a nest or in a nest made outside a handler; a cause
  of another type is there, unnamed; each level named by the class it was made around, an
  application's own `nested_exception` class by itself; a failure kind (final) thrown with
  `throw_with_nested` drops its cause. linux-gcc, linux-clang and windows-clang.
  `windows_error_page_test` (`tests/windows/`) renders web's error page there.
- `throw_trace_causes_microsoft_test` (2 cases, windows-clang): with one word of a real
  nest's `exception_ptr` or record changed, the cause is there without a name.
- `throw_trace_windows_test` (throw-trace-windows): how records follow Windows' copies.
- `throw_causes_qemu` (`tests/freestanding/throw_causes.cpp`) wraps twice in an image and
  prints three traces, each level named by its class, the nest holding three pool slots
  and none after: kvm-x86_64, qemu-aarch64, qemu-aarch64-kernel, qemu-riscv32 and
  qemu-cortex-m.
- `coro_exceptions_qemu` (coro's image, with the capture) prints a caught exception's
  awaited part, eleven frames from nine awaits deep to the detached starter, each named
  from the ELF by `tools/symbolize/symbolize.py`, on the same five profiles.
- `throw_lifetime_qemu` (`tests/freestanding/throw_lifetime.cpp`) retains four primaries
  across eight more throws, compares every original frame, checks dependent-to-primary
  slot identity, exact five/four/zero pool occupancy, and never-thrown absence on all
  five profiles. Only this image selects the typed five-slot runtime and capture.
  `throw_lifetime_capacity_refused` checks a mismatched six-slot accessor cannot link.
- `throw_default_lifetime_qemu` additionally retains three primaries across eight
  throws in the ordinary four-slot runtime on all five profiles. It selects the
  test-only `VTR_THROW_DEFAULT_LIFETIME` source variant of throw_causes.cpp; the
  original cause image remains a stable footprint control.
- `throw_lifetime_without_tests` configures the real root with tests disabled and
  checks ordinary compositions remain while all new lifetime/stress targets are absent.
- `throw_trace_names_test` (13 cases) on the table `trace_names.py --fixture` writes:
  every function by any offset inside it, gaps and ends, a 255-byte name and a short
  buffer, types by exact offset, refused headers, a cut name, a restart past the end,
  `open_at`, the application's functions in a classed table and none in an unclassed one,
  an appended table's footer placed and refused (`appended_at`);
  `throw_trace_names_fuzz` with its seeds (a table, and one appended to a file). The
  writer's own tests are `tools/tests/test_trace_names.py`; in an image,
  `hello_web_qemu` (names on the page); appended to a Linux program, throw-trace-linux's
  `throw_trace_linux_appended_test`, `hello_web_twin` and `hello_web_linux`.

The rest of this file is about how long a trace lives: the tests above and what was
measured when its storage was made.

# Trace lifetime verification

The three affected component gates pass after merging main at 94592186: GCC, Clang,
ASan/UBSan, lint, dependency checks, release, standalone examples/tests, component
footprint checks, and the five architecture link probes. Current TSan suites also pass.
The link probes use the profiles' actual garbage collection; these results do not
claim no-GC whole-library link coverage.

## Image footprint provenance

Baseline source revision: 4edce413 (plan-only HEAD 6242b52a). Before any source edit,
named builds produced throw_causes and freestanding_link_probe on kvm-x86_64 and
qemu-aarch64. Their ELFs and maps are retained under
/tmp/vtr-m5-trace-artifacts/base, by preset. nm confirmed both link the actual cxxabi
runtime; only throw_causes selects the wrapped throw and capture storage.
Final ELFs/maps are retained under /tmp/vtr-m5-trace-artifacts/final. All five stress
link graphs and maps contain only the stress runtime archive; ordinary cause maps
contain no stress archive. Each stress ELF names capacity-five state/slot accessors.

| Preset / image | text | rodata | data | bss |
|---|---:|---:|---:|---:|
| kvm-x86_64 / throw_causes baseline | 53127 | 6900 | 3864 | 479267 |
| kvm-x86_64 / freestanding_link_probe baseline | 113159 | 7444 | 3032 | 479267 |
| qemu-aarch64 / throw_causes baseline | 60024 | 6272 | 3480 | 557216 |
| qemu-aarch64 / freestanding_link_probe baseline | 105080 | 6080 | 2624 | 557216 |
| kvm-x86_64 / throw_causes current | 53799 | 7300 | 3960 | 495651 |
| qemu-aarch64 / throw_causes current | 60024 | 6672 | 3576 | 565408 |

After typed state and ABI selection changes, every unselected section remains exactly
the baseline size on both architectures. Template operation/accessor symbols rename
with unchanged code byte sizes; whole binaries are not claimed identical. The selected
ring grows from 1120 to 17920 bytes on x86 (16 configured cores), and to 8960 bytes on
AArch64 (8 configured cores). Section deltas include alignment/padding. Only programs
selecting capture reserve these records. Default exception capacity remains four.

The stress fixture alone uses a distinct five-slot runtime archive. Its runtime states
and trace storage are 14848/22400 bytes on x86, 7424/11200 bytes on AArch64. Relative to
the ordinary four-slot owner, this adds 160 runtime bytes and 280 trace bytes per core.
Both maps select the stress archive, without the default cxxabi archive. nm identifies
the capacity-five state and slot accessor symbols.

The kvm-x86_64-1core comparison builds revision 4edce413 with footprint.py --base,
then the current tree. The unselected probe is exactly unchanged: text 112727,
rodata 7364, data 2992, bss 466978. Selected throw_causes changes text 52711 -> 53143
(+432), rodata 6820 -> 7060 (+240), data 3840 -> 3904 (+64), bss 466978 -> 466978
(+0). Its one-core ring stays 1120 bytes. Multicore storage growth follows configured
topology, rather than the number of cores currently started.

## Lifecycle results

The four retained primaries survive eight later sequential throws. Every original
machine frame, object address and frame count matches after dependent rethrows. The
fixture checks dependent-to-primary slot mapping, five slots while a fresh/dependent
throw is caught, four afterward, zero after final release, and absence for a reused
slot containing a never-thrown make_exception_ptr object.

| Profile | throw_lifetime_qemu |
|---|---:|
| kvm-x86_64 | PASS 1.3 s |
| qemu-aarch64 | PASS 6.0 s |
| qemu-aarch64-kernel | PASS 0.2 s |
| qemu-cortex-m | PASS 0.2 s |
| qemu-riscv32 | PASS 0.2 s |

Full component gates run 8 cxxabi, 10 throw-trace and 5 Linux ctest tests on GCC, Clang
and ASan/UBSan, including examples, fuzz replay and footprint checks. Unit case counts:
capture 16, image stand-in 3, awaited 5, causes 8, names 13; cxxabi
runtime/LSDA/personality/RTTI 16/8/11/3; Linux capture/appended 10/5. Individual unit
suites take 0.1 s, except Linux capture 0.3 s and the image stand-in 0.5 to 0.7 s.

The final native regression matrix also passes cause capture and coroutine normal,
detached-panic and pool-exhaustion images on every profile. Respectively, times are:
x86 1.4/1.5/1.5/1.4 s; AArch64 5.9/6.0/6.1/5.9 s; kernel 0.2/0.2/0.3/0.2 s;
Cortex-M 0.3/0.2/0.2/0.3 s; RV32 0.2/0.2/0.2/0.3 s. Capacity-six link refusal passes
on all five (0.3 to 0.4 s); matching-five control is killed by the refusal oracle.

An additional ordinary-four-slot image retains three primaries across eight later
throws: x86 1.5 s, AArch64 6.0 s, kernel/Cortex-M/RV32 0.2 s each. Its separate
test-only source variant preserves the original cause image as a footprint control.
The default-path ring-index mutant is killed independently of the five-slot variant.

Single-core integration: hello_web_qemu PASS 17.1 s, m1_uefi PASS 22.3 s (ready after
13.40 s); 15 named build steps took 40.1 s. The M1 test's missing build-target label was
fixed before launching it; its plan changed from a whole-tree fallback to the named
web_app_uefi_test target.

Final TSan: cxxabi runtime 16 cases, capture 16, image stand-in 3, awaited 5, causes 8,
Linux capture 10 all pass. Linux capture takes 11.2 s; image stand-in 0.7 s; others
0.1 s. The missing-host-lock mutant is rejected under TSan.

Disabling tests initially failed root configuration with unknown cxxabi-stress.
All new lifetime compositions are now guarded consistently. The real-root no-tests
fixture retains ordinary runtime/cause targets and rejects every stress/lifetime
target reference. It configures without building, using the presets' CI throwaway
credential choice. All five profiles pass: 0.9/1.1/1.1/1.0/1.0 s; removing the guard
is killed. The tests-enabled capacity-five images remain the positive controls.

## Hosted timing

2026-12-19 quiet window, tools/bench/collect.py --runs 5 throw_trace_bench, lock held;
Intel i7-4810MQ 2.80 GHz, 8 hardware threads, unpinned; Ubuntu Clang 20.1.2 optimized.
Load 0.66 to 0.71; fastest median of five. Raise/catch with capture: 3119.9 ns/op;
find a caught failure's record: 20.4 ns/op. Current timings only, no speed ratio claimed.

## Adverse oracles

The retained-trace test first asserts each captured record names the concrete caught
object. Comparing later copies only to snapshots from the same lookup would accept a
lookup that consistently returned another live exception's record; mutation testing
found and removed that weakness in the initial oracle.

The null-destructor case frees a table full of int exceptions, then retains sixteen
larger exceptions. Different allocation sizes prevent address reuse from concealing
missing final-release cleanup. The full-table reentrant destructor case additionally
requires an entry to be released before the original destructor runs: its new throw
cannot reuse the original object's still-allocated address.

The image stand-in compiles actual capture and slot accessor sources with two configured
cores over real portable runtime pools. Platform index selection and the final throw
handoff alone are stand-ins. Same-index objects on distinct cores stay independent;
dependent-primary identity, foreign-core refusal and invalid platform-index panic are
checked. Real exception_ptr references remain core-local in image runtime tests.

The sequence-change defensive mutant is an expected survivor: hosted record accesses
are locked; the fixture does not mutate an image entry during a same-core record copy.
Cross-core writers have separate storage. This is disclosed as unmodeled defensive
coverage, rather than a killed mutant or a thread-safety proof from a seqlock.

## Mutation scope and results

Final scope was audited with --spec SPEC --since main --indices and --estimate, one
affected spec at a time. Explicit splits execute the entire audited union, with native
oracles last; the earlier branch-only ledger was not the final scope.

| Spec | Since-main indices | Result | wall seconds |
|---|---|---|---:|
| hal/linux/throw-trace-linux/tests/mutations.json | 0-17 | 14 killed, 4 expected survivors | 35.46 |
| libraries/core/cxxabi/tests/mutations.json, host | 0-7,10,12-30,84,87-90,96-99 | 37 killed | 100.12 |
| same, native | 36-39,83,95 | 6 killed | 19.77 |
| libraries/core/throw-trace/tests/mutations.json, host | 0-2,4-7,9-14,16-55,58,61-62 | 51 killed, 5 expected survivors | 97.05 |
| same, native/configuration | 15,56-57,59-60,63-64 | 7 killed | 18.28 |

Total: 124 selected, 115 killed, 9 expected survivors, no invalid mutations. The
default-path mutant 63 was rerun after formatting its new oracle and killed again.
Expected survivors retain their reasons in each spec: four Linux lookup/interceptor/
mapping cases; throw-trace's two defensive capture guards, two name-table cases and
the redundant when_all child boundary. These are not claimed killed. Superseded since:
a `when_all` child has no boundary any more, and that survivor's entry is replaced by two
entries on the walk's tagged join link (indices 40 and 41), whose results are in the
spec's latest run, not in this table.
