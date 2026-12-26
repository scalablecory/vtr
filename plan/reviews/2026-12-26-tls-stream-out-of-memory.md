# `tls-stream`: what a stream does without memory for its sender

Index: ids `TSM-`. Subject: `libraries/security/tls-stream`: a stream whose sender gets no
memory.

Found at 7934bcf77 by the session that builds `web::serve` over https: a test that refuses
each block of the default pool in turn, during a request. No review of the whole
component.
[`2026-12-26-tls-stream-out-of-memory.patch`](2026-12-26-tls-stream-out-of-memory.patch)
is a proposed fix with its tests, for `git apply`; `tls-stream` is claimed by the Linux
lead, so nothing is changed on main.

### TSM-1 — confirmed: with the default pool empty, a secure stream ends the program or waits for ever

`include/vtr/tls_stream/detail/stream_state.hpp`, `ensure_pump()`. High.

`ensure_pump()` is `noexcept`, and for each send that finds no pump running it calls
`vtr::start_detached(pump())`. That takes two blocks, and either can be refused:

1. **The pump's frame** (from the stream's `Frames`): `out_of_space` is thrown inside the
   `noexcept` function, so the program ends (`std::terminate`).
2. **The frame that starts it** (always from the default pool): `start_detached` returns
   false, which nobody looks at. `pump_running_` stays true, so a flush, a handshake,
   `quiesce()` and all later writes wait for a pump that does not run.

Decision 0124 wants out of memory answered at once. A caller cannot work around the
second: the `Frames` parameter does not reach that block.

**Shown on main:** with only the patch's `tests/stream_memory.cpp` and its
`CMakeLists.txt` line on 7934bcf77, all four new cases of `tls_stream_test` fail on
linux-gcc: the two for the pump's frame abort ("terminate called after throwing an
instance of 'vtr::out_of_space'"), the two for its starter end with the simulated world
having nothing left to do. They are a client's handshake against a silent peer, and a
write on a standing connection, the server's end first.

**hello-web, by reading, not run:** its https server (`platforms/web-host/common`,
`tls_slot`) runs its connections over the same `stream_state`, and its images link
`ensure_pump()`, as the sizes below show. A connection that sends in the moment in which
the pool has no block and no page would hit it.

**The proposed fix:** the failure is caught and the result looked at. If the pump did not
start, what is queued is dropped and the stream is broken in both directions: the
operation and every later one throw `out_of_space` (`no_buffer_space`). An alert's failure
that came before is kept. `fill_input()` looks at the failure first, since a peer that
never got our message would not answer. `shutdown_write()` and a write without `flush`
still return as if all were well, and the next operation throws, as after a failed
transport write.

**The choice to check:** reads fail too, though what was received could still be read. The
alternative breaks only the output, and then a handshake needs a check of its own.

**Sizes** (`tools/footprint/footprint.py diff --symbols hello_web`, base 7934bcf77):

| Image | Symbols | `ensure_pump()` | `fill_input()`, resume | `.text` |
|---|---|---|---|---|
| kvm-x86_64 | +113 bytes | 287 to 373 | 601 to 628 | +128 |
| qemu-aarch64 | +108 bytes | 248 to 324 | 524 to 556 | +0 |

**Run with the fix:** `tls_stream_test`, 39 cases, on linux-gcc, linux-clang and
linux-asan; its three new mutations, killed; `tools/commit_checks.py`.

**Not run:** the component's gate, its older mutations, `tls_stream_bench`, the frame
budgets, clang-tidy, hello-web's twins and QEMU tests, `linux-tsan`, windows-clang, the
32-bit images. `tls_stream_test` is now built with `REFUSES_NTH`, so it compiles its
libraries' sources into itself.
