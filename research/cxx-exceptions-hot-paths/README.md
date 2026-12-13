# Probes for cxx-exceptions-hot-paths.md

The measurements of [../cxx-exceptions-hot-paths.md](../cxx-exceptions-hot-paths.md):
errors as values (the tree's code) against errors as exceptions (variants written beside
it) on three hot paths and two synthetic propagation chains, on the four no-OS targets.
Single objects and small static programs only; nothing builds the tree. Output goes to
`build/eh-hot/` of the checkout. The link and run machinery (`sys.S`, `stubs.c`,
`eh_end.S`, the per-target link lines in `run_link.py`, the preset command extraction in
`measure_tu.py`) is reused from [`../cxx-exceptions-rtti-noos/`](../cxx-exceptions-rtti-noos/README.md).

| File | What it is |
|---|---|
| `http_head_eh.hpp`, `.cpp` | `head_parser::feed`, `parse` and `too_large` of `libraries/net/http/src/parser.cpp` with each `return fail(...)` a throw of `bad_request` through one cold out-of-line helper; "incomplete" stays a `bool` |
| `hpack_eh.hpp`, `.cpp` | HPACK `decode_integer`, `read_string`, `decode_string`, `huffman_decode` and `decoder::decode` of `libraries/net/http2` with `std::unexpected` a throw of `hpack_failure` and the `if (!r) return std::unexpected(r.error())` lines gone |
| `tcp_parse_eh.hpp`, `.cpp` | `tcp::parse` of `libraries/net/tcp/src/tcp.cpp`, throwing `bad_segment` instead of returning `std::nullopt` (`tcp_input.cpp` has nothing to throw; it is measured unchanged with `-fexceptions`) |
| `callers.hpp`, `.cpp` | The three call sites as the library has them (`server_head.hpp`, `connection_headers.cpp`, `stack_protocols.cpp`), `-DVARIANT_RC` or `-DVARIANT_EH` |
| `chain.cpp` | Four non-inlined layers between a failure and its handler: plain functions (`sync_top`) and lazy coroutines (`coro_top`, vtr's `task` reduced; the EH promise keeps a `std::exception_ptr`) |
| `driver.cpp` | Runs each case under `probe_mark` markers (first operation, one, two) and checks every answer; `-DPROBE_BENCH` makes it a hosted timing program |
| `libc_extra.c` | `memchr`, which the tree's units need beyond `stubs.c` |
| `measure.py` | Compiles everything per target with the preset's exact command (from the main checkout's `build/<preset>/compile_commands.json`), reports code, unwind and LSDA bytes per hot function, links both drivers against the stock runtime, runs them and counts instructions per case under qemu-user (`-one-insn-per-tb -d exec,nochain`) |
| `bench.sh` | ns per operation on x86-64, hosted, from the objects `measure.py` left |

Commands, from the checkout root:

```sh
python3 research/cxx-exceptions-hot-paths/measure.py   # four targets, about 3 minutes at load 12
sh research/cxx-exceptions-hot-paths/bench.sh          # after measure.py; x86-64 only, 10 seconds
```

`measure.py --target x86_64` limits it to one target; `--keep-logs` keeps the qemu
traces. Each linked driver exits 0 when every case gave the right answer (otherwise the
id of the first wrong case, 60 to 62 for the counters checked at the end).

Instruction counts are exact and do not depend on load: qemu-user logs one line per guest
instruction with `-one-insn-per-tb`, and the steady-state cost of a case is (two
operations) minus (one operation) between markers, which removes the marker calls and
the first operation's one-time work (reported separately as "once").
