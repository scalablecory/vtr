# multicore-http

Decision 0029's hosted multicore composition: one `exec::executor` per selected CPU (the
`topology` default: one per physical core of the first allowed CPU's node, SMT siblings
only when `--cores` asks for more, all within the process's affinity), each on a
thread pinned with `topology::linux_sysfs::pin_this_thread`, with its own io_uring ring
(created on that thread: the ring is single-issuer) and its own `SO_REUSEPORT` listener
on the shared port (`uring::tcp_options::reuse_port`), so a connection stays on the core
that accepted it.

Cores share nothing but messages: each has an `sync::mpsc_ring` inbox, a
`uring::doorbell` (an eventfd its ring reads) and a `sync::wake_flag`. A sender pushes and
rings only when the consumer has said it is about to sleep. Stop is a message as well (a
`cancel_source` belongs to its core); each core then sends core 0 its final request count,
and core 0 stops once it has them all.

Teardown order: a doorbell is closed only once no one can ring it. A producer rings after
its push, so its consumer can drain the message and stop before the ring; a latch counts
the senders out before any core closes its doorbell. TSan found the race this closes.

The per-core protocol (messages, `send`, the pump, `core_main`, the server state) and the
self test's load are `multicore_app.hpp`'s, generic over the doorbell, listener,
connector and group. `sim.cpp` (ctest `multicore_http_sim`, label `sim`) is the simulated
twin: one executor per core, all driven in one thread with the simulator, each core
serving on its own native-stack host (standing in for `SO_REUSEPORT`). A doorbell there
posts the waiting pump to its own core's executor. It checks that every core serves,
that the stops and final counts travel by message and add up, and that the doorbells
ring. It runs on a clean link and over four seeds of loss, duplication and reordering,
with doorbell waits that fail (backed off and counted), and with a single core.
Mutations: a sender that never rings, and core 0 stopping before every count is in,
each fail a test. What the twin cannot cover is a push landing between `prepare_sleep`
and the second drain (one thread runs nothing between them): that lost-wakeup race is
covered by the hosted self test and the TSan build.

```sh
multicore_http               # serve on an ephemeral port until killed
multicore_http --self-test   # 4 cores; 4 client threads send 400 requests over 40 connections
```

Each core serves 320 connections at once (256 clients and room for connections lingering
after `max_requests_per_connection`), with a connection and a response buffer for each, 512
ring operations and 512 timers. A connection past the limit gets a 503. The pools match the
limit: when they were smaller (32 buffers against a limit of 64), the connections past 32
got 503s, which wrk counted as answers (`research/benchmarks/m2.md`).

The self test (ctest `multicore_http_runs`, also under linux-asan and linux-tsan) checks
every answer, that the counts summed by message on core 0 are 400, that more than one
core served, and that the doorbells rang. `multicore_footprint` shows the doorbell and
pinning in this binary; the M1 footprint gates forbid them (and the rings, where their code
is emitted rather than inlined) in the single-core images.
