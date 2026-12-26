---
paths:
  - "examples/**"
  - "platforms/**"
---

# Compositions: applications, boards and their twins

`platforms/` and the applications in `examples/` are the composition roots, the only code
that may depend on everything. The invariants that bind them most are in `CLAUDE.md`:
every composition has a simulated twin, and secrets and seeds come from entropy (a
config field for one has no default).

A host's output sink (a log drain, a console) never blocks the executor: its writes are
non-blocking, dropping and counting when the reader stalls, and a host writing to a pipe
ignores SIGPIPE: on a single-core host the drain's core runs everything, so a blocked
`write(2)` stops the server. The dropped lines are reported on
the same sink, before the next line that goes out ("log: N lines dropped: ..."), and a
sink that cannot be made non-blocking says so once at start-up rather than silently
blocking (`log-linux`'s `fd_out::never_blocking`).

A composition's pools take pages as their load asks (`paged_buffer_pool`, decision 0113
item 7); a `fixed_buffer_pool` holds its peak from boot, so only simulations and tests
(a `sim/` or `tests/` directory, `sim.cpp`, `sim_*.cpp`) name one. Checked: `check.py
lint`'s `fixed-pool`.

## The twin

- A composition's image and its simulated twin share one composition class; the twin
  builds against the simulator and runs in ctest with fixed seeds and link faults, so a
  composition bug reproduces before it reaches TAP or QEMU.
- The twin lives in `examples/<app>/sim/`, as the web app's does.
- A twin case checks what a client can see change (a fresh mDNS announcement on the
  link, an answer at the new address), not only the state the test reads from the host.

## Where builds are defined

- The goal: `platforms/<board>/CMakeLists.txt` defines every image, test and footprint
  gate for that board, and the application's source stays under `examples/<app>/`. Today
  the UEFI and GEM images are still defined in `examples/web-app/cmake/` (one file per
  service or board, which `examples/web-app/CMakeLists.txt` includes), and the
  `rp2350-gpsdo-hat` application lives in `platforms/` (phase 13h's D8 moves them).
- The web app's builds are the table in `examples/web-app/README.md` ("Builds": target,
  entry file, where it is defined, preset, macros, network, twin, tests). A new build is
  a row there in the same commit.

## Variant macros

- A compile-time variant macro is declared in its application README (the web app's
  "Variant macros" table), with who sets it and what it selects. Advice: not checked.
- A macro never changes a constant in a shared header; pass such a value as a template
  parameter or a config struct, so a mismatch is a compile error.

## Footprint gates

A composition that selects a library gets a footprint gate
(`tools/footprint/footprint.py check --forbid/--require`, as in
`examples/web-app/cmake/uefi.cmake`), so the compositions that don't select it stay free
of it. Checked: the gates are ctest tests, and `check_release.py` checks that a README's
`Footprint gate:` names a registered one.

A change that renames, replaces or stops linking a function greps the CMake files for it
first (`grep -rn NAME --include=CMakeLists.txt --include='*.cmake'`): a `--require`
naming it fails only on the image presets, which a library's gate does not build.

A ring-drop warning in an image's console ("dropped N records on core") is a fault to
explain, not a timing condition, even when main's console shows it too: it means every
sink lost records. A test fix that waits for a log line to arrive goes to the lead as a
design question before it is committed.

A new event-log record per request or per connection states which outputs show it (the
console, `/log`, the display) and how many console lines it adds per request; the same
measure applies to every record the batch adds or declines. A test that needs a
display-only record reads it from `/log` or the display, not the console: a console check
asserts that the console's reader should see the line.
