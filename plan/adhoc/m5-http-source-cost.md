# HTTP source bindings: cost and tests

Branch codex/m5-http-source-bindings, base c92f5e98 (the baseline of every comparison, in
a tree of its own). The policy is
[decision 0122](../../design/decisions/0122-http-buffer-sources.md). The web application,
the hosts and the images still refuse at once: their roots are the next unit.

## The ordinary server

Baseline against branch: size of every allocated section, size and name of every sized
symbol, name of every symbol, and every coroutine's largest frame (`tools/frames/frames.py
diff`). The sources of these programs are byte-identical in the two trees.

| Program | linux-gcc | linux-clang |
| --- | --- | --- |
| `http_hello` | identical | identical |
| `http_uring_bench` | identical | identical |
| `http_test` | identical | identical |
| `http_awaited_test` | identical | identical |
| `http_mixed_test` | identical | identical |
| `http_pulled_test` | see below | identical |

`http_test` with GCC also numbers four local constants differently (`C.2507.0` is
`C.2514.0`, and so on), at the same sizes.

Frames changed: 0 in all six on both compilers. The `http_exceptions` image (streaming and
buffered handlers) is identical in sections and symbols on kvm-x86_64 and qemu-aarch64.

`http_pulled_test` with GCC first differed: `.text` 64 bytes larger, `.relro_padding` 64
smaller, every symbol the same size and name (170,220 bytes of functions in both). GCC had
emitted `server_config::valid` before the pool's functions instead of after them, because
`server_config.hpp` was included before `buffer_pool.hpp`; the rest was alignment. With
`buffer_pool.hpp` included first, a probe build was identical in every section. The
branch keeps the sorted include order, so the difference stands: 64 bytes of padding in
that one test program, no code.

## The selected server

tests/freestanding/http_sources_probe.cpp (removed by 11b's L1; object only, sizes from
`nm -S`; the two 64-bit columns agree, and so do the two 32-bit ones):

| Type | linux-gcc, linux-clang | qemu-riscv32, qemu-cortex-m |
| --- | --- | --- |
| `http::connection`, ordinary and selected | 168 | 88 |
| `http::source_state` | 64 | 48 |
| `source_stream` over its inner stream | +80 | +56 |

Coroutine frames, GCC debug build, `http_sources_test` (selected) beside `http_test` and
`http_awaited_test` (other handlers, so only an indication): `wait_storage` 304,
`wait_response` 248, `wait_request` 112 and `flush_in_time` 88 are new; `send_from` 344
against 304, `finish` 280 against 232, `run` 232 against 224.

`http_hello_exchange`, whose root changed from the ordinary to the selected ring and
server, text bytes: 143,406 to 172,661 with GCC (debug), 121,187 to 138,838 with Clang
(optimized). This includes decision 0121's selected ring, not the HTTP waits alone. A held
response's own time is 456 and 1,584 of those bytes.

With Clang that program's connection frame (`connection::run`, which holds the frames it
awaits) is 9,416 bytes, 552 of them for the held response's own time. A separate coroutine
for that send took it to 13,296, near the 16 KiB frame class, and was dropped. The web
application's selected frame is not measured: the next unit's roots should check it.

No throughput or instruction count was measured for the selected server.

## Tests

All pass on linux-gcc, linux-clang and linux-asan:

- `http_sources_test`, 65 cases over simulated streams, and scripted ones for the bytes
  accepted at the deadline or the stop. The pulling and mixed kinds, the held response's
  own time and the refusal over the connection limit are tested here only, with fixed
  pools, not on the native stack or io_uring;
- `http_sources_transport_test`, 7 cases: recovery with two connections, one leaving,
  then reuse and a detached body; expiry; the server's stop; each on the native stack and
  on io_uring, with fixed pools and refusing paged ones, starved of request and of response
  buffers. A stalled send whose wait counts against its deadline is on the native stack
  only: on loopback the kernel's buffers decide when a send stalls.

On linux-gcc and linux-clang: `http_sources_refused_0` to `_5`, and the interop tests
`http_interop_exchange` and `http_pipeline_interop_exchange` against the selected root
(the first on linux-asan too). The probe object compiles for qemu-riscv32 and
qemu-cortex-m; the waiting server has not run on a no-OS target.

## Mutations

52 new entries in `libraries/net/http/tests/mutations.json`: 49 killed, 3 survive as
expected (repeated deadline checks that an earlier one makes unreachable in these tests).
Two early returns after a wait that ended, `expect: survives` in the first round, are now
killed: without them a 503 follows a held response whose send failed. The one older entry
whose line changed (`web`'s entry 48) was updated and killed.

Not rerun: the older entries whose file or oracle this branch changed, 464 by the first
round's `tools/mutate.py --estimate --since main` (about 6.9 hours).
