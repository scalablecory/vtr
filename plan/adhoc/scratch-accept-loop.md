# Scratch: one accept loop, multishot accept (phase 11b, L2)

Order, each step committed green:

1. `io::accept_loop` + `io::accept_policy` (`libraries/io/async-io/include/vtr/io/accept_loop.hpp`);
   the gate takes an optional wake token. Convert http's serve_with first, footprint diff
   (hello_minimal kvm-x86_64), message the lead with the shape.
2. Convert http2's serve_with, bulk, https_server's accept_plain and accept_tls,
   https_app's serve. Footprint diffs on the witnesses.
3. Op table `more()` transition (one slot, several completions); ring reap path for
   multishot CQEs (F_MORE); `ring::descriptor_freed()` fired at each real close.
4. uring multishot listener: one multishot ACCEPT, a queue bounded by the connection limit
   (pages on demand; past the limit or refused memory: closed, counted), rearmed on the
   next accept after the kernel ends it; close and cancel without a leaked slot.
5. Deferred-close wake: uring listeners expose `descriptor_freed()`; accept_loop passes it.
6. Linux host uses the multishot listener. Listener contract suite over uring (plain and
   multishot) and the native stack on the simulator.
7. Mutations, gates, plan ticks.
