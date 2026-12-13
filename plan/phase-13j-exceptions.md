# Phase 13j: C++ exceptions in no-OS images

C++ exceptions as an opt-in mode per image (`VTR_EXCEPTIONS`), with an in-tree runtime,
designed in [research/cxx-exceptions-hot-paths.md](../research/cxx-exceptions-hot-paths.md)
(measurements, taxonomy, migration path) and
[research/cxx-exceptions-rtti-noos.md](../research/cxx-exceptions-rtti-noos.md) (the
runtime's parts). Added on 2026-12-13 at the owner's request: the owner is interested in
exceptions shrinking hot paths and in moving the library to use them where they pay, and
wants the phase done before any hardware work (phase 15). It does not gate M5; it runs
after M5.

What the measurements say, and so what this phase does: exceptions pay in deep,
synchronous call chains that carry an error out of several frames (HPACK's decoder lost
16 to 22% of its code on 64-bit; a plain six-deep chain lost about half). They gain
nothing in flat parsers that fail in place (the HTTP/1.1 head parser, `tcp::parse`), cost
87 to 279% in code carried through coroutine chains, and make each failure 3 to 60 times
dearer, which matters wherever a peer chooses the failure rate.

## Decisions (Claude, under the owner's direction, 2026-12-13)
1. **One mode per image.** `VTR_EXCEPTIONS` is chosen by the composition; every library
   in the image is built in that mode. An image without it carries no runtime symbol and
   no unwind table (a footprint gate on every existing image).
2. **The runtime is in-tree** (the from-scratch rule): a DWARF CFI unwinder for x86-64,
   AArch64 and RV32, an EHABI unwinder for Cortex-M, the personality routine and LSDA
   parser, and the `__cxa_*` layer. Exception objects come from a fixed per-core pool;
   exhaustion is a panic. No general-purpose heap and no TLS.
3. **No RTTI.** A closed set of exception types, matched by the runtime without
   `type_info`; `vtr::raise` is the only throw.
4. **The taxonomy** (research, "Which errors"): contract violations panic; exhaustion,
   input a peer sends at line rate, peer behaviour and cancellation stay values;
   exceptions are allowed for I/O failure, malformed stored input and connection-fatal
   protocol errors, in synchronous code only.
5. **Coroutines are a conversion boundary.** A task's body may throw and catch inside;
   what leaves a task is a value (`task<std::expected<T, E>>`). No exception crosses
   `co_await`, so `task`'s layout is the same in both modes.
6. **`noexcept` boundaries:** interrupt handlers, completion callbacks, timer callbacks
   and the executor loop, checked in the concepts that accept them.
7. **Never throwing:** TCP, IP, UDP, ICMP, Ethernet, DHCP, DNS, mDNS, NTP input, the
   HTTP/1.1 head parser, executors, timers, ISRs and drivers' completion paths.
8. **A go/no-go gate** after the first conversion (E10). It covers the file-system
   metadata paths and the devicetree parser. If those images do not shrink, the phase
   stops there, and the result is recorded.

## Items
- [ ] E1. Decision record: decisions 1 to 8, superseding decision 0004's second and
      fourth bullets (the next free number; `- Governs:` the new directories). Then the
      rule edits the research drafts: `CLAUDE.md` "Freestanding profiles",
      `.claude/rules/code.md`, `plan/rules.md` and the `new-library` gates (a library
      that throws is gated in both modes).
- [ ] E3. The `VTR_EXCEPTIONS` build option, the `kvm-x86_64-eh` and
      `qemu-cortex-m-eh` presets, linker scripts that keep the tables, and an
      "exceptions off" footprint gate on every existing image.
- [ ] E4. The DWARF unwinder: CFI parser and row interpreter, `.eh_frame_hdr` search,
      two-phase raise and resume. x86-64 first, then AArch64 and RV32.
- [ ] E5. The personality routine, LSDA parser, `__cxa_*` layer, per-core pool and caught
      stack, closed-set matching, and `vtr::raise`.
- [ ] E6. The EHABI unwinder and `__aeabi_unwind_cpp_pr0/1/2` for Cortex-M.
- [ ] E7. Tests on all five no-OS presets: both sides, nested throws, pool exhaustion,
      an ISR frame, a frame with no table. Fuzz targets for the CFI and LSDA parsers.
- [ ] E8. A post-link check that every function in an exceptions image has an unwind
      entry. A whole-image measurement of the M1 composition with exceptions on and
      nothing throwing, recorded with the machine.
- [ ] E9. The `task` conversion boundary (`unhandled_exception` to `expected`) and its
      tests.
- [ ] E10. `fat`/`exfat` metadata paths and the devicetree parser throwing inside, with
      values at their entries. Image size before and after; the go/no-go for E11,
      recorded here and in the research.
- [ ] E11. If E10 showed a gain: the HPACK decoder and the TLS handshake message parser,
      each throwing inside and converting to the connection error at its entry. Fuzzed
      in both modes, with executions per second recorded as the cost evidence.

E2, the `noexcept` checks for callbacks and handlers, is useful without exceptions and is
in phase 13h.
