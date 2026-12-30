# Self-review: 10,000 connections by h2 on Hyper-V, and the suite's side of it

- **Date:** 2026-12-30. **Task:** phase 12r: the joiner and `on_hyperv.py`, the shop as an
  image for Hyper-V, one core and several, the load tool's wait at the end, PostgreSQL's
  pool by turn, memcached's patience, http2's places, and the search for why 10,000
  connections by h2 were slow and lost requests.
- **Branches and merges:** `load-windows` (dd0fe7858, b3ba7a740, 9a7e15ff7, 5771b4956,
  fd2f87626, 6babbaa4c), `http2-used-slots` (39a228397 as eb76ed3df), `cached-ram`
  (12c00dd81 as 7db2c2440).
- **The lead's notes:** the last merge had no conflict and needed no fix. Before it only
  `showcases/hello-web.md` conflicted and was measured again. Eight images on kvm-x86_64,
  the page tables and the memory map on linux-clang and linux-asan, and
  `a64_memory_qemu` passed.

## What would have found the uncached RAM first

Our page tables took the GiB from 3 to 4 GiB for devices, so every load of RAM there went
past the caches: 89 ns in place of 1. The suite's machine got that RAM when its memory
went from 1,024 to 4,096 MB (a98af54f2, 19:51 on 2026-12-29). The repair was committed at
03:18 (837ebd051), seven and a half hours later.

**The sign was in my own build folder before the search began.** At 19:36 the check of all
rows had run `browse` by h2 with 2,000 connections on the machine of 1,024 MB: 14,499
requests a second, in a run of one second. The slow runs were at 10,000 connections and
4,096 MB, with 1,196 to 2,430. Two things differed, and the lead and I spoke of one, the
connections. I found that file only while writing this. Three looks, each a minute or two,
in the order in which I would take them now:

1. **The same row at 2,000 connections, with 1,024 and with 4,096 MB.** It is
   `on_hyperv.py`'s `MEMORY`, and no code. It was never run, so I do not know how much
   slower the second would have been: that hangs on where the heap's pages lie.
2. **The time of a load, on the machine itself.** A chain of pointers through 32 KiB in
   each 256 MiB. 88 ns in 32 KiB can only be memory without a cache. This is
   `hyperv_cached_ram_demo`, which ran for 1.4 s on Hyper-V.
3. **The profile, with the time of a load beside it.** The samples alone would have
   misled: they were spread over all parts, the databases' clients first with a quarter.
   It was the two lines about memory that spoke, and I had added those as an afterthought.

What came before it, and what each was worth:

| Tried | What it was |
|---|---|
| PostgreSQL's pool by turn | a real fault: 9,692 statements on one connection. Repaired |
| memcached judged silent when we were late | a real fault, made visible by the slowness. Repaired |
| `stack::poll()` in turns of 1 ms | built with seven tests and six mutants, then taken out: slower, no cure |
| Our receive buffer (the ring) of 1, 8 or 15 MiB | suspect, dropped, suspect again; never shown |
| Segments sent again, a larger window | followed the slowness, or were worse |
| http2's walk over all 100 places | a real defect, but a tenth of the instructions with 32 connections, and none to be seen with 10,000. Repaired |

**The argument that I missed.** On Linux a request took some 95,000 instructions with
10,000 connections, as with 32. On Hyper-V the core was busy for 0.5 ms with each, which
is some 1.7 million cycles at 3.4 GHz. The image also has TCP and the card in that time,
which the count on Linux leaves out, but they do not make up 18 cycles for each
instruction. That is memory, a trap to the host, or waiting. I had both numbers in one
section of phase 16's details and wrote "not told apart yet" below them.

**What finds it next time:**

- `cached_ram_qemu` and `cached_ram_edges_qemu` fail when a page of RAM is uncached, on
  QEMU's `pc`, which puts RAM there as Hyper-V does. No other image test could: on `q35`
  only devices are in that GiB.
- An image warns at its start when pages of its RAM stay uncached for want of a table.
- `hyperv_cached_ram_demo` on a real host. **Nobody is told to run it**: no skill and no
  tool names it. That is the first recommendation below.
- What none of these sees: memory that is slow for another reason (large pages that the
  host took apart, another node's memory). Only the time of a load shows that, and the
  tests do not judge it.

## Process

- **I looked where I had tools, not where the fault was.** KVM on `q35` was the vehicle,
  and the fault cannot exist there. That KVM lost nothing in five runs was a finding about
  the difference between two machines. A list of what differs (memory map, card, clock,
  host) would have had the memory on its first line. I used it as a reason to load KVM
  harder.
- **KVM gave causes of its own.** Dropped frames at the tap, and passes of 0.7 s that were
  the host handing out memory page by page. I told the lead that the long pass was the
  cause, and had to take it back.
- **One good series was taken for a cure.** Seven runs without a loss became "your two
  repairs cure the loss". Six runs by turns showed that it was chance. From then on
  everything went in pairs by turns, and the last proof took three pairs: 1,875 to 2,014
  against 18,806 to 19,027.
- **What went right:** the profile as an image to run in pairs; the machine `pc` with 3500
  MiB, which showed the fault under KVM and so gave it a test; the wait of the load tool,
  which made a slow server and a lost request two different things.

## Inefficiency

- **My counters slowed what they counted.** 750 KB of lines on the one core that serves:
  531 to 920 requests a second against 4,501 to 4,517. A run on Hyper-V was thrown away.
- **`typeperf` watched the wrong cards.** It lists the adapters at its start, before the
  machine is there. Its zeros in seven runs spoke against the ring, wrongly.
- **Quiet times.** Much was written without a build while others measured. Twice a
  commit's check compiled mutants in such a time, 31 s each.

## Rework

- **Four repairs of `cached-ram` came from the fresh reader,** none from me. On a machine
  with 16 cores and nine cards 380 pages stayed uncached in silence, since I looked at one
  range at a time; my demo counted whole blocks of 2 MiB and so missed every edge; no test
  said which types of the firmware's map are RAM; `map_mmio` could still panic late.
- **A test that could not show its fault.** `cached_ram_edges_qemu` first had nine random
  number devices at 3583 MiB, and its mutant lived. Nine network cards at 3300 MiB gave
  the reader's 380 pages.
- **The first demo for Hyper-V panicked** ("CPU lacks x2APIC"): it linked no timer for
  that host. The text now says what to link.
- **The random test of http2's places broke the protocol itself** (too many streams,
  frames on ended ones), so most runs ended early. The counts of what each run reached,
  which the test asserts, showed it. The CHANGELOG had said 8 bytes for a connection where
  it is 16.
- **The joiner called again without a pause** when a database was dead: 3,015 calls in 4
  s. The lead's question found it, and the test for it is his.
- **`done` ran over its ten minutes** by 1 min 32 s for http2's places, after a first
  NOT FINISHED.

## The work product

- `map_gib(g, g == 3)` was a guess about a PC's memory in the one place that has the
  firmware's map beside it. Now only what the map names as RAM is cached. The guess had
  been right on every machine of the tests.
- The page tables are in a file of their own, and a hosted test holds them against a plain
  list for random maps. That should have been their form from the start.
- Open: no test boots a machine that runs out of tables; the warning was seen by hand.
  Whether segments still come out of order with the buffer of 1 MiB was not counted since.

## Scripts and tools

- **`hv_run` with `hyperv_cached_ram_demo`, before a table on Hyper-V.** Input: the memory
  that the table will use. Output: one line, the uncached pages and the slowest time of a
  load. It costs seconds, and would have saved the search.
- **The image's profile** (samples by part, and the time of a load in 8 and 512 MiB) lives
  on `many-profile` alone. It found the cause. As a tool: an option of the shop's image
  that prints it at the end, and nothing in between.
- **`suite.py --memory A,B`**: one row on Hyper-V with two sizes by turns, as the pairs
  were made with a scratch script.

## Instructions

- "A cause goes into a page, a README or a comment only after a run that counted it and
  could have shown it wrong." It does not name messages to the lead, and mine sent the
  search the wrong way twice.
- The `debug-network` skill says "the deterministic simulator first". That is right for a
  protocol. For one that is slow on one host alone, the first question is what that host
  has that the others lack, and no skill asks it.
- `measure`, section 3, has the count of instructions first. It does not say what to do
  when the instructions are the same and the time is not.

## Recommendations

- **Skill (`add-board`, `measure`):** on a new host, or with a new size of memory, run
  `cached_ram_demo` (for Hyper-V its own image) before any measurement.
- **Skill (`measure`):** the same instructions and many times the time: measure a load in
  32 KiB at several addresses before any theory about the network.
- **Skill (`debug-network`):** what fails on one host alone starts with a table of what
  differs from the host where it works, the last change of its settings on top, and with
  the last good run found by its file.
- **Agent file:** a cause told to the lead has the same bar as one in a page: say
  "suspected", and what would show it wrong.
- **Agent file:** a cure is claimed from pairs by turns alone, never from a series after
  the change.
- **Script:** the check before a table on Hyper-V, and the image's profile as an option.
- **Code:** one image test of the network on `pc` with more than 3 GiB, so that the
  drivers run with RAM there too.
