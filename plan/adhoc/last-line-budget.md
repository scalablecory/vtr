# The last line's budget: floors, levers and prices

Moved word for word from [the plan](../tools/e-ci.md).

## The last line is one cold run inside 3,600 s with every compiler and preset present (the lead, 2026-12-24: not several runs, which would be the multi-hour testing the owner removed)

**The last line is one cold run inside 3,600 s with every compiler and preset
present** (the lead, 2026-12-24: not several runs, which would be the multi-hour
testing the owner removed). Its scopes and levers below are built; with them the
estimate is still about three times the budget, and the cut below, which the lead
chose, gives every stage after linux-gcc a share of what is left. Before the
scopes, the floor of every stage's whole selection, from `tools/ci/cost.py
estimate` on main's trees (2026-12-24; each build step priced
from its `.ninja_log`, a ccache hit at linux-gcc's time for its source times the
trees' ratio; tests at `CTestCostData.txt`; wall = CPU / 8): build CPU-s, build s,
test s:

| stage | build CPU-s | build s | tests s |
|---|---|---|---|
| linux-gcc | 14,014 | 1,752 | 350 |
| linux-clang (×1.64 gcc) | 23,250 | 2,906 | 174 |
| linux-asan (×7.55 from 10 real compiles: not credible) | 98,394 | 12,299 | 1,959 |
| linux-aarch64 | 7,867 | 983 | 1,728 |
| kvm-x86_64, -1core | 3,273 | 409 | 379 |
| qemu-aarch64, -kernel | 4,603 | 575 | 260 |
| qemu-cortex-m, qemu-riscv32 | 739 | 92 | 14 |
| linux-tsan, linux-fma | 565 | 71 | 34 |
| linux-fuzz (whole tree before; its targets now) | 7,179; 1,484 | 897; 186 | 185 |

Calibration: linux-gcc's cold build predicted 1,754 s against 1,589 s measured. With
linux-asan at a credible two to three times gcc (28,000 to 42,000 CPU-s; measure it),
the builds alone are 10,500 to 12,300 s and the tests 3,100 to 5,000 s, before tidy
(about 1,000 s), release, packages, standalone and boot-netns (about 400 s): four to
five times the budget. linux-gcc and linux-clang's builds alone (4,658 s) are over it.
Levers, with their estimated saving:
- The last line's plan, cold, at 8 jobs (`tools/ci/cost.py`'s prices over each stage's
  scope on main's trees, 2026-12-24; build s = CPU-s / 8, tests at
  `CTestCostData.txt`, the longest test bounding a stage):

  | stage | tests | build CPU-s | build s | tests s | stage s |
  |---|---|---|---|---|---|
  | format, regenerate, deps-full, compliance | | | | | about 200 |
  | linux-gcc, whole tree | 1,341 | 14,511 | 1,814 | 350 | 2,164 |
  | linux-clang, own | 608 of 1,328 | 14,915 | 1,864 | 65 | 1,929 |
  | linux-asan, own (gcc's 8,551 CPU-s for the same targets, times 2 to 3) | 595 of 1,309 | 17,100 to 25,650 | 2,140 to 3,210 | 486 | 2,630 to 3,700 |
  | linux-tsan, linux-fma, own | 19 | 565 | 71 | 34 | 105 |
  | kvm-x86_64, qemu | 133 of 262 | 2,319 | 290 | 111 | 401 |
  | kvm-x86_64-1core, qemu | 79 of 180 | 558 | 70 | 143 | 213 |
  | qemu-aarch64, qemu | 61 of 162 | 1,398 | 175 | 101 | 276 |
  | qemu-aarch64-kernel, qemu | 106 of 194 | 2,867 | 358 | 63 | 421 |
  | qemu-cortex-m, qemu-riscv32, qemu | 64 of 150 | 681 | 85 | 14 | 99 |
  | linux-aarch64, arch | 131 of 1,042 | 911 | 114 | 553 (`fmath_test` alone) | 667 |
  | fuzz, its targets, 180 s | 74 | 1,484 | 186 | 185 | 371 |
  | tidy, one command per source (unmeasured cold) | | | | | about 800 |
  | boot-netns, release, packages, standalone, interop-runner | | | | | about 400 |
  | **total** | | | | | **10,700 to 11,750** |

  Over the 3,600 s by 7,100 to 8,150 s, about three times. The largest stages:
  linux-asan (its ratio is unmeasured), linux-gcc's whole tree, linux-clang,
  the six images together (1,410 s), tidy. linux-gcc's whole tree and the stages
  before it alone take about 2,360 s, leaving about 1,240 s for every other stage,
  whose builds and tidy alone need 6,150 to 7,200 s.
- ccache is not a lever: "cold builds included" (the owner, 2026-12-23) prices every
  compile as a miss. Even warm, the stages the old logs time add up past the budget
  (linux-aarch64 2,466 to 2,726 s, linux-gcc 826, linux-tsan 580, linux-fma 680).
