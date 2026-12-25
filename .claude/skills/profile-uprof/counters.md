# The counters

For `profile-uprof`: what each name counts, how far it was checked, and what cannot be
counted. All of it is of a Ryzen 9 5950X (Zen 3) with Windows 11 build 26300 and WSL2 on,
checked on 2026-12-24. The sets of `--counters` are `SETS` in `tools/perf/win_counters.py`.

## AMD's events

Prefer these: their meaning is AMD's. The code is the event and its unit mask, as uProf
lists them. `tools/perf/counters/zen3.wprp` defines them.

| Name | Code | Counts |
|---|---|---|
| `AMD_CYCLES` | 076 | cycles not halted |
| `AMD_INSTRUCTIONS` | 0C0 | retired instructions |
| `AMD_OPS` | 0C1 | retired macro-ops; a fused pair is one |
| `AMD_BRANCHES`, `AMD_BRANCH_MISPREDICTS` | 0C2, 0C3 | retired branches, and those mispredicted |
| `AMD_LOADS_STORES` | 029:07 | loads and stores dispatched |
| `AMD_MISALIGNED_LOADS` | 047:03 | loads that cross a boundary |
| `AMD_DEMAND_FILLS` | 043:5F | lines brought into the L1 data cache for a load or store: the misses that the program may wait for |
| `AMD_DEMAND_FILLS_DRAM` | 043:48 | those that came from memory |
| `AMD_DC_FILLS` | 044:5F | lines brought in for any reason, prefetches included |
| `AMD_DC_FILLS_L2`, `_L3`, `_OTHER_CCX`, `_DRAM` | 044:01, :02, :14, :48 | those by where they came from; `_L3` has the other L2 caches of the same CCX in it |
| `AMD_L2_DATA_HITS`, `AMD_L2_DATA_MISSES` | 064:F0, :08 | requests of the L1 data cache that the L2 had, or had not |
| `AMD_L2_CODE_MISSES` | 064:01 | the same for code: misses |
| `AMD_DTLB_MISSES`, `AMD_DTLB_WALKS` | 045:FF, :F0 | misses of the L1 data TLB, and those that the L2 TLB missed too |
| `AMD_ITLB_WALKS` | 085:07 | the same for code |

**How far they were checked.** A program that walks 256 MiB at random was counted on
Windows, and by the same codes in WSL2, as the difference between one pass and three:

| Events | Windows over WSL2 |
|---|---|
| instructions, ops, branches, mispredictions, loads and stores, misaligned loads, demand fills, data TLB | 0.92 to 1.08, most within 1% |
| `AMD_DC_FILLS` and each of its sources | 0.62 to 0.70 |
| `AMD_L2_DATA_HITS`, `AMD_L2_DATA_MISSES` | 0.82, 0.54 |
| `AMD_L2_CODE_MISSES`, `AMD_ITLB_WALKS` | too few to say |

WSL2 may fetch more to translate addresses in a VM, which would explain the second and
third rows; that is a guess. So do not set those beside a count of WSL2.

## Windows' own names

They need nothing in the registry; `--counters windows` takes six. Counted beside AMD's:

| Name | Is |
|---|---|
| `TotalCycles` | `AMD_CYCLES` |
| `InstructionRetired`, `FRRetiredx86Instructions`, `TotalIssues` | `AMD_INSTRUCTIONS` |
| `BranchInstructions`, `FRRetiredBranches` | `AMD_BRANCHES` |
| `BranchMispredictions`, `FRRetiredBranchesMispredicted` | `AMD_BRANCH_MISPREDICTS` |
| `DcacheAccesses`, `DCAccess` | one event, 7% above `AMD_LOADS_STORES` there |
| `DcacheMisses` | 3% above `AMD_DEMAND_FILLS` there, so nearly that |
| `CacheMisses` | 6% above `AMD_L2_DATA_MISSES` there |
| `IcacheIssues`, `ICFetch`; `IcacheMisses`, `ICMiss` | fetches and misses of the instruction cache by their names; not compared |

## What a count holds

- The threads of the program itself, from its start to its end, and the interrupts taken on
  them. A program that it starts is not counted.
- `run` pins the timer collection to `--cpu`, and not the counted runs.
- On `random_bench`'s `siphash24` it gave 193.2 instructions an operation twice, and
  callgrind 193.1 for the Linux build.

## What cannot be counted on Windows

- **An event with a code above 0FF,** such as the op cache (28F) and the instruction cache's
  tags (18E). Windows keeps eight bits of a code and counts another event without a word.
  `AMD_IC_*` and `AMD_OPCACHE_*` were entered so once. They are out of the registry and the
  tool refuses them, but `wpr.exe -pmcsources` lists them until the PC restarts.
- **Floating point operations** (003): one cycle can add more than a single counter takes.
- **What the hypervisor keeps.** The program is an ordinary process on the host, not in WSL2
  or a VM. But with WSL2 or Hyper-V on, the hypervisor starts below Windows itself, and
  `wsl --shutdown` changes nothing: it stays until a restart without it.

| Of the processor | Windows host | WSL2 (Linux builds) |
|---|---|---|
| Core counters, whole program | the names above | any AMD event by its code |
| Samples of core counters, so counts by function | none came, elevated, by Windows' API or by `wpr.exe` | work: 1684 samples of 1.68e9 instructions at one per million |
| IBS: samples of single instructions, with load latency | uProf lists "No" | no `ibs` device |
| L3 and data fabric counters | uProf lists "No" | not tried |

uProf's own counters (`assess`, `cpi`) are refused, elevated too: it looks whether the
Windows feature `VirtualMachinePlatform`, which WSL2 needs, is on.

## By function

The cheapest first; the last two are the owner's to decide:

1. Count two benchmarks that differ in the function.
2. Sample the Linux build in WSL2 through `perf_event_open`. A raw event (type 4) has the
   event in bits 0 to 7 and its unit mask in bits 8 to 15: `0x4843` is
   `AMD_DEMAND_FILLS_DRAM`. No tool of the tree does this yet, and code that only Windows
   runs is out of its reach.
3. WSL2 and Hyper-V off for a session: a restart each way, and no WSL or VM meanwhile. It
   should bring all of it back. uProf looks at the feature and not at the hypervisor, so
   stopping only the hypervisor at boot may not satisfy it. Not tried.
4. Linux started on the bare machine, for Linux builds: `perf` with IBS. Not tried.
