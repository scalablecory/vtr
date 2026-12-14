# research

What was learned from standards, other projects and products, and what was measured,
kept where the code and plan can cite it. How a document here states its sources is in
[FORMAT.md](FORMAT.md).

| Path | What it holds | How to query it |
|---|---|---|
| [`benchmarks/`](benchmarks/) | Published comparisons against tuned alternatives, with their machine, load and method (`m2.md`, decision 0030) | by file |
| [`build-and-test-time.md`](build-and-test-time.md) | Where build and test time goes (ccache misses, whole-tree builds, header costs, `-O0` tests, configure) and the proposed fixes, measured with their load | read the section; each number gives its command |
| [`coverage.md`](coverage.md) | Code coverage of the M1-path libraries, and the reason for each uncovered error path | `tools/coverage/coverage.py` reproduces it |
| [`cxx-exceptions-hot-paths.md`](cxx-exceptions-hot-paths.md) | Whether exceptions shrink vtr's hot paths (HTTP/1.1 head, HPACK, TCP input, deep plain and coroutine chains) on four targets, an error taxonomy, a runtime design that fits the rules and a migration plan (probes in `cxx-exceptions-hot-paths/`) | read the document; `measure.py` and `bench.sh` reproduce the numbers |
| [`cxx-exceptions-rtti-noos.md`](cxx-exceptions-rtti-noos.md) | What C++ exceptions and RTTI would take on the no-OS targets: the runtime pieces, what the toolchains' runtimes need, measured costs, prior art and options (probes in `cxx-exceptions-rtti-noos/`) | read the document; the probes reproduce the numbers |
| [`drivers-13f.md`](drivers-13f.md) | Phase 13f's open driver items: sources, register subsets, ordering and coherency, what QEMU models, the register model and test plan of each, and the order to run them in | read the item's section before starting it |
| [`exceptions-api-conventions.md`](exceptions-api-conventions.md) | Phase 13j's groundwork for E1: every component's error sites classified (throw, value, panic) with counts per E9 layer, the draft API conventions and exception hierarchy, the contract-suite changes, the rule drafts, risks | read the section; `exceptions-api-conventions/survey.py` reproduces the counts |
| [`gcc-coawait-operands.md`](gcc-coawait-operands.md) | GCC 13 and 14 miscompile a `co_await` beside `&&`, `\|\|`, `?:` or a comma (a later operand's class-type objects built before the await) and in a loop condition (no short-circuit); the sites in vtr | read it; `gcc-coawait-operands/repro.cpp` reproduces it |
| [`general-purpose-allocator.md`](general-purpose-allocator.md) | General-purpose heap allocators (mimalloc, snmalloc, tcmalloc, jemalloc and others), how they are judged, and the vtr heap's design (phase 13i) | read it; section 6 records the decisions |
| [`hardware-ready-13k-pi.md`](hardware-ready-13k-pi.md) | Phase 13k's Raspberry Pi 4B and 5 items (1, 8 to 18, 23): ranked sources with licences, register and protocol subsets, what QEMU 11.1.4 models, draft "To verify on hardware" lists, risks and order | read the item's section before starting it; "Changes this research suggests" lists what changes the plan |
| [`hardware-ready-13k-wireless.md`](hardware-ready-13k-wireless.md) | Phase 13k items 19, 20 and 22: the CYW43xx SDIO backplane, FullMAC protocol and its model, WPA2/WPA3 per firmware image and the crypto gaps, hostapd over `mac80211_hwsim`, Bluetooth H4 bring-up and peers, Espressif's QEMU fork and the ESP32-C3 first | read the item's section before starting it; section 6 lists what changes the plan |
| [`projects/`](projects/) | Studies of other products and projects, with their probes and measurement programs: the DigiZoid SmartVektor patents and hardware, and the Contour audio work (`contour/`, `smartvektor/`) | by file; the owning plan (`plan/adhoc/`, phase 13d) links each |
| [`protocols/compliance/`](protocols/compliance/README.md) | One requirement-level matrix per specification: section, level, status, code and the test that proves it | `tools/compliance/compliance.py show <spec> <regex>`; `check` audits the claims |
| [`protocols/standards.md`](protocols/standards.md) | The standards register: each RFC or other specification the code follows, the parts implemented, the deviations, dated | read the entry for the specification |
| [`register.md`](register.md) | Leads from the architecture proposal that nobody has verified; none may justify a decision | by id (`R-0004`) |
| [`txstore-12e.md`](txstore-12e.md) | Phase 12e's groundwork: what SQLite's, LMDB's and littlefs's suites and the crash-consistency papers check, mapped to items 10 and 14; the embedding-index and RaBitQ evidence and datasets; optimistic validation's pitfalls; the design's risks, ranked | read the section before starting the item it names; section 5 lists what bears on a decision |
| [`vm-and-cloud-13g.md`](vm-and-cloud-13g.md) | Phase 13g's Hyper-V and cloud items: the TLFS, VMBus and its references, QEMU 11.1.4's `hv-*` and VMBus, the simulated VMBus host, VHDX and VHD, ENA, MANA, IMDS, the Azure WireServer, the `uring` NIC features; host lists, risks, order | read the item's section before starting it |
| [`web-minimal-api.md`](web-minimal-api.md) | A minimal API for 12d's `web`: ASP.NET Core minimal APIs and controllers and nine C++, Rust and Go routers compared; what a vtr server and image take today (lines, sizes, boot to first response); the design (a constexpr-generated route trie with header predicates, compile-time ambiguity errors, typed binding on the per-request arena), the hello world twice, the one-command image, and the plan items (probes in `web-minimal-api/`) | read the section; the probes' headers give their commands |

The table is sorted by path, so that workers' new rows merge cleanly.

Nothing is relied on until it is checked against its primary source. Other projects are
references and test peers; their code is not copied, and their licenses are respected.
