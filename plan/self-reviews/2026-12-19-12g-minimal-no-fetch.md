# Minimal no-fetch composition self-review

Date: 2026-12-19. Task: phase 12g's GCC minimal no-fetch footprint failure.
Branch: `codex/m5-minimal-no-fetch`. Implementation: `177ad823`, final worker
commit `f6c22e6a`. Lead merge: `f14bbcac`, no conflicts or implementation
corrections. Main merged before this review through `a2e9f70d`.

Lead validation: GCC's no-fetch gate passed after a 3.4 s build and a 0.1 s test;
post-merge deps passed in 89 s. Showcase measurement rebuilt 15 steps in 41.7 s;
published sizes stayed unchanged. Separate tidy failures remain open; no outer
pass, push or milestone closure is claimed.

## Process

The failing names were not evidence of linked resolver or HTTP-client machinery.
Inspection found exactly two constructor aliases at the same address, each
reported as 99 bytes. Disassembly showed that the incoming fetcher pointer was
ignored. The application already stored no fetcher when none of its routes bound
one. The concrete type still appeared in its constructor signature and mangled
name, contradicting the absence gate.

Selecting `no_fetcher` before forming the concrete application type, and using
that selected pointer type at all three hosts, removed the unwanted naming
dependency. The selected branch keeps the original fetcher type. The gate stayed
unchanged. A focused twin case checks both selections; a compiling mutant that
always retains the concrete fetcher is killed.

## Inefficiency

The initial combined rule-file read was too large and its output was truncated.
Narrower sections would have preserved context and made omissions visible. No new
reading rule is needed; the existing bounded-reading instruction covers this.

The lead scoped native comparisons to the actual changed opt-out composition.
The existing selected events application has Linux and simulation hosts, not a
native image. Inventing an eight-image matrix around another application's
fetcher would have cost builds without proving this implementation.

Hosted GCC baseline builds benefited from cache: minimal 1.3 s, events 1.5 s;
changed builds took 11.4 s and 33.0 s. Clang baseline/changed minimal builds took
22.3/17.5 s, events 56.9/20.2 s. Native minimal baseline/changed builds took
28.7/7.6 s on x86-64 and 32.1/8.0 s on AArch64. These are observed build times,
not performance comparisons or estimates calibrated for another machine load.

## Rework

The source implementation needed no behavioral correction after its first build.
Formatting changed two headers and the new test once. One README sentence needed
a later line wrap. Merging main caused a generated PLAN conflict, resolved with
`tools/plan.py resolve`; the separate M5 validation finding survived.

The selector mutation leaves a mutant test binary after restoring the header.
The selected twin was rebuilt and rerun on both compilers before reporting, so
the working artifacts again matched the committed source.

## The work product

All six comparisons were byte-neutral in `.text`, `.rodata`, `.data` and `.bss`:
minimal and selected events on GCC and Clang, plus native minimal on x86-64 and
AArch64. GCC's constructor names changed; Clang's names did not, because those
constructors were already inlined. There is no claimed runtime byte saving.

The changed common alias and three pointer sites keep the implementation small.
The new marker is not an allocated object or runtime switch. The existing route
and state semantics remain covered by the selected events twin's 16 cases,
IPv4/IPv6 Linux host tests, the main twin's 103 cases and two memory cases, all
passing on GCC and Clang.

Both native minimal images served the greeting and stored item through slirp:
6.74 s on x86-64 and 11.30 s on AArch64, including boot. Actual UEFI selected
`route_app`/application types compiled with both hosted compilers using the UEFI
headers. This is type-selection evidence, not a native selected-fetch runtime
test. That coverage remains in the separate UEFI events item; no product image
was added just to erase the distinction.

## Scripts and tools

The existing footprint tool supplied matching-base builds and comparisons.
Its symbol-byte accounting counts constructor aliases separately: two 99-byte
names do not mean 198 bytes of machine code. Comparing section totals and
deduplicating addresses prevented a false cost claim. A useful small improvement
would label name-summed totals explicitly or also report distinct-address code
bytes; no such tool change was made here.

Temporary smoke and type probes used the existing QEMU runner and probe tool.
The smoke checked HTTP response bodies, bounded startup to 45 seconds, and
stopped its own guest runner in cleanup. No generic repository tool was needed.

## Instructions

The brief's requirement to distinguish type names from linked implementation was
important. Its requirement to keep the gate intact prevented an easy but weak
filter change. The lead's scoped native matrix was more useful than applying
every image rule to an unrelated selected program.

Final checks included source/size/format lint, all mutation specifications
(146 specs, 5,350 entries), docs and plan checks, whitespace checks and deps
(88 s). The selected native runtime and full one-core showcase tests were not
run, as reported; outer and last-line remained the lead's work.

## Recommendations

- **script:** Clarify alias accounting in `footprint.py --symbols`: distinguish
  name-summed byte totals from distinct-address code bytes, so constructor aliases
  cannot be mistaken for additional runtime code.
- **prompt:** For a forbidden-symbol failure, inspect matching symbol kinds and
  shared addresses before inferring linked implementation or proposing removal
  costs. The current brief already did this well.
