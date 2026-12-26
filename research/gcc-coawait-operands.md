# GCC: a co_await beside &&, ||, ?: or a comma, and in a loop condition

- **Observed:** 2026-12-14. GCC 14.2.0 (Ubuntu 14.2.0-4ubuntu2~24.04.2, `/usr/bin/g++-14`)
  and GCC 13.3 (`/usr/bin/g++`); Clang 20 (`/usr/bin/clang++-20`) for comparison.
- **Sources:** GCC's bugzilla, PR 101027 ("co_await in a `while` condition does not
  short-circuit", filed against 11.1, with a second report of `foo && co_await foo->f()`
  crashing) and PR 114728 (linked to it from a fold expression). Their status could not
  be read: bugzilla and its sourceware mirror refuse automated clients. No report was
  found for the operand-ordering case below.
- **Reproduced:** yes, `gcc-coawait-operands/repro.cpp` (no vtr headers; its header
  comment gives the commands): 9 wrong results of 12 under both GCCs at -O0, -Og and -O2
  with ASan and UBSan (which report nothing); all 12 right under Clang 20.

## What GCC does

1. In a full-expression where `&&`, `||`, `?:` or a comma operator follows a `co_await`,
   an object of class type built in a later operand is built before the await: a
   temporary (`conn.alpn() == "h2"` builds two `std::string_view`s) or a class-type
   argument passed by value (`check(read())`). It sees the state from before the await,
   and it is built even when `&&` or `||` short-circuits, side effects included. Scalars
   (`co_await t && flag`) are read in order. An argument of a later `co_await`'s call
   is hoisted the same way.
2. In a loop condition (`while`, `for`, `do ... while`), every awaited operand of `&&`
   and `||` is awaited: `while (!ended && co_await flush())` flushes when `ended` is
   true. An `if` whose await is the last operand (`if (!spd || !co_await enumerate())`)
   and an assignment (`ok = ok && co_await step()`) short-circuit correctly. This is
   PR 101027.
3. In a `co_return`, an awaited operand of `&&`, `||` or `?:` is awaited whatever the
   operand before it says: `co_return c ? co_await a() : co_await b()` runs both, and
   `co_return ok && co_await step()` always steps. So does a `?:` inside an `if`'s
   condition. The value is right; the side effects are too many. An initializer
   (`const auto r = c ? co_await a() : co_await b();`) and an assignment run one.
   Observed 2026-12-26 with GCC 14.2.0 at -O0 and -O2 on `vtr::task`; Clang 20 runs one
   in each. The repro above does not have these.

The task type does not matter: `vtr::task`'s awaiter is not involved, and the repro
fails with a task of its own and with an awaitable whose `await_ready` returns true.

## In vtr

Found in `examples/https/sim.cpp`'s uploader: `if (co_await
https_app::handshake_ended(ts) && conn.alpn() == "h2")` read the ALPN before the
handshake set it, so the HTTP/2 upload test failed every run under GCC 14 (rebuilt from
the original line on 2026-12-14: the case fails; awaited into a local, it passes).

A scan of the tree's full-expressions (this date) found two more sites whose result
changes under GCC, both loop conditions in `libraries/net/http2/tests/http2_adapter_test.cpp`
(`while (!ended && co_await flush(p) && co_await read_some(p, stop))` and `while (co_await
flush(p) && co_await read_some(p, stop))`): a flush or read runs after the condition is
already false. They now await in the loop body. `libraries/platform/usb/include/vtr/usb/recovery.hpp`'s
`if (... && co_await path_->present(stop))` is an `if` with the await last, which GCC
gets right.

Of the third kind the tree had one (2026-12-26), in `examples/storage-demo/uefi.cpp`:
`co_return` of two checks `&&` an awaited unmount. It awaits into a local now, and
unmounts after a failed check with every compiler.

## The check and its backlog

The rule is in `.claude/rules/code.md` ("Correctness rules reviews keep catching"), and
`tools/check.py lint` holds it (`await-operand` in `tools/lint/source_lint.py`). The sites
it found on 2026-12-14 are its backlog in `tools/lint/ratchet.json`; none changes its
result under GCC, for these reasons:

| Site | After the await | Why GCC's order changes nothing |
|---|---|---|
| `examples/hosted-http-client/client_app.hpp` (1) | `&& co_await fetch(c, "POST", ..., body, ...)` | the early objects are `string_view`s of literals and of `body`, which the first fetch does not change; the second fetch's frame is not created early |
| `examples/reverse-proxy/proxy_app.hpp` (4) | a chain `&& co_await request(..., "GET", "/big", ...)` | as above: literal `string_view`s and scalars |
| `examples/web-app/sim/https.cpp` (1) | `? 1 : 0` | scalars only |
| `hal/lan95xx/fuzz/rx_fuzz.cpp`, `libraries/platform/usb/tests/hid_test.cpp` (1 each) | `\|\| !co_await read_configuration(..., buf, {})`, and `is_lan95xx(d.descriptor)` | an empty `cancel_token` and a span over a fixed buffer; `is_lan95xx` takes the descriptor by reference |
| `libraries/net/dhcp6/include/vtr/dhcp6/dhcp6.hpp` (2) | `\|\| stop.requested() \|\| !bound_` | scalars only |
| `libraries/net/http/tests/http_test.cpp` (3) | `? 1 : 0`, and `\|\| !co_await out.flush()` | scalars only |
| `libraries/platform/usb/tests/recovery_test.cpp` (1) | `&& co_await until_up(x, time::seconds(10))` | `time::seconds(10)` is a constant |

Each is still worth rewriting when its file is next opened (the ratchet then shrinks):
the next edit to such an expression can add an operand GCC gets wrong.
