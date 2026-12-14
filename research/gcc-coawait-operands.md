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
already false. The other sites hoist only constants (a string literal's
`std::string_view`, `time::seconds(10)`, an empty `cancel_token`) or read only scalars
after the await, among them `libraries/platform/usb/include/vtr/usb/recovery.hpp`'s
`if (... && co_await path_->present(stop))` (an `if` with the await last) and
`libraries/platform/usb/tests/recovery_test.cpp`'s
`co_await until_down(...) && co_await until_up(x, time::seconds(10))`.

The rule that follows is in `.claude/rules/code.md` ("Correctness rules reviews keep
catching"); the check and the two loop fixes are open in phase 13j, under E7.
