# 0024: Library sub-areas

- Status: accepted (the owner, 2026-12-08: "phase 7 should start immediately", in
  answer to whether it starts with this proposal)
- Date: 2026-12-08
- Phase: 7
- Governs: `cmake/`, `libraries/`, `tools/`

## Context
`libraries/` is one flat directory of 25 components. Phase 7 groups them into sub-areas
before the standalone releases fix package names and paths (plan/done/phase-07, first item).
The second item adds a compile-time hardware abstraction layer (`hal/`) that will take
every hardware-, hypervisor- or host-OS-specific implementation, so the grouping should
leave those where `hal/` can take them without a second move of everything else.

What a library is called is visible in three places, and each can move separately:
1. its source directory (`libraries/<name>/`), which only contributors see;
2. its CMake target (`vtr::<name>`), which every consumer's build names;
3. its include path (`<vtr/<dir>/...>`), which every consumer's source names. These are
   already not the directory names: `async-io` is `vtr/io`, `executor` is `vtr/exec`,
   `netstack` is `vtr/net`, `simulation` is `vtr/sim`.

## Alternatives
- **A. Move directories only.** `libraries/<area>/<name>/`; targets and include paths
  unchanged. A mechanical change to CMake, tools (check-deps, check.py, footprint,
  coverage, ci.sh) and the documents' paths; no source file changes. Consumers see
  nothing.
- **B. Directories and include paths.** As A, and headers move to
  `<vtr/<area>/<name>/...>` (`vtr/net/tcp/tcp.hpp`). Every source file's includes change
  (several thousand lines), and `vtr/net` is today the netstack's own path, so it would
  have to become `vtr/net/stack`. Namespaces would follow or diverge from the paths.
- **C. Directories, include paths and targets** (`vtr::net::tcp`). As B, with every
  CMake consumer changed too.

## Decision
A, now. The sub-areas:

| Area | Libraries |
| --- | --- |
| `libraries/core/` | core, buffer, pools, allocators, coro, sync, time, telemetry, random |
| `libraries/io/` | async-io, executor, simulation |
| `libraries/net/` | ethernet, ip, udp, tcp, netstack, dhcp, mdns, http |
| `libraries/hosted/` | uring, allocators-hosted, random-linux (host-OS specific; `hal/` takes them in the next item) |
| `libraries/platform/` | acpi, pci (firmware and bus parsing; `hal/` decides whether they stay portable) |

`core` the area and `core` the library share a name: the library becomes
`libraries/core/core/`, which is ugly but unambiguous; renaming the library is option B's
kind of change and is left with it.

Include paths and target names are settled separately, before the standalone releases
(phase 7 "Release each M1-path library standalone"), in one record that also settles
namespaces, so consumers change once.

## Consequences
- Easier: the tree reads by area; `hal/` can absorb `libraries/hosted/` and `drivers/`
  in one move; check-deps can state rules per area.
- Harder: every path in the documents, plans and skills changes once; links in old
  commits' messages go stale.
- Revisit if the release work chooses B or C: it then moves the headers, not the
  directories.

## Evidence
Include directories per library as of 2026-12-08 (`ls libraries/*/include/vtr`): the
directory names and include paths already differ for four libraries, and two libraries
(`random`, `random-linux`) share `vtr/random`.
