# 0035: Component names that differ from their include path and namespace

- Status: accepted (decided by Claude under the owner's 2026-12-09 delegation)
- Date: 2026-12-09
- Phase: 8
- Governs: `hal/linux/allocators-hosted/`, `hal/linux/random-linux/`,
  `hal/linux/topology-linux/`, `hal/windows/allocators-windows/`,
  `hal/windows/random-windows/`,
  `libraries/core/time/`, `libraries/io/async-io/`,
  `libraries/io/executor/`, `libraries/io/simulation/`, `libraries/net/netstack/`

## Context
The 2026-12-09 review (C-O1, C-O2) found components whose CMake target, include
directory and namespace do not match, so a reader cannot go from one to the others:

| Component (target) | Include | Namespace |
|---|---|---|
| `async-io` | `vtr/io/` | `vtr::io` |
| `executor` | `vtr/exec/` | `vtr::exec` |
| `simulation` | `vtr/sim/` | `vtr::sim` |
| `netstack` | `vtr/net/` | `vtr::net` |
| `topology-linux` | `vtr/topology/` | `vtr::topology::linux_sysfs` |
| `random-linux` | `vtr/random/` | `vtr::random` |
| `allocators-hosted` | `vtr/allocators_hosted/` | `vtr::alloc` |

and `core/time` (target `vtr::time`, the clock and duration types) sits beside the `time`
area (`libraries/time/`, the timekeeping-algorithm libraries), which has no target of its
own. Decision 0024 chose to move directories only and keep targets and include paths;
this record settles whether these seven are renamed.

## Alternatives
- **Rename to match** (`vtr::io` target, `vtr/async_io/` and so on): every consumer's
  build and about eighty source files change, for preview libraries (0.4.0) whose
  packages already ship under these names; `vtr::exec` and `vtr::io` would become longer
  in every call site.
- **Keep, with an index** (chosen): `tools/check.py list NAME` prints target, directory,
  include path and namespace for any of them (it was written for this), and the
  directory READMEs say it once.
- **Rename `core/time`** to `clock`: its namespace `vtr::time` holds `duration`,
  `instant` and the clock concepts, which every library uses; the `time` area's
  libraries use their own namespaces (`vtr::stability`, `vtr::gpsdo`, ...), so no
  identifier collides. The confusion is only in the directory tree.

## Decision
Keep the seven names and `core/time`. `tools/check.py list` is the index; each
component's README states its target, include path and namespace in its first lines.
For new components the target, include directory and namespace match (with `-` in the
target as `_` in the path and namespace), except a backend implementing a portable
interface (`random-linux` provides `vtr::random`'s entropy source), which takes the
interface's include directory and namespace and says so in its README.

## Consequences
No churn for consumers or for the code in flight. The mismatch stays for readers, with
one command to resolve it. Revisit before 1.0 of any of these libraries, when renaming
costs less than it will after.

## Evidence
`tools/check.py list` output for the seven, 2026-12-09; `git grep` of their include paths:
79 files.
