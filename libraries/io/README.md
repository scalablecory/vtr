# io

The I/O contracts, the scheduler that runs code waiting on them, and the simulator that
implements them for tests. Protocol libraries depend on `async-io`'s concepts, and only
compositions pick the backend: `hal/linux/uring` on Linux, `hal/` drivers and a platform
on an image, `simulation` in a test ([ARCHITECTURE.md](../../ARCHITECTURE.md)).

| Library | What it is for |
|---|---|
| [`async-io`](async-io/README.md) | The concepts (`byte_stream`, `stream_listener`, `datagram_socket`, `packet_device`, `block_device`), completions, cancellation, the operation table, and the contract suites every implementation passes (decision 0011) |
| [`executor`](executor/README.md) | One core's cooperative executor: ready queue, timers, the run loop with the I/O sources, task scopes and races, the interrupt handoff (decisions 0016, 0029, 0093) |
| [`simulation`](simulation/README.md) | A deterministic world in virtual time with seeded faults: simulated streams, datagram networks, Ethernet segments and allocation failure; hosted only |

## How they depend on each other

`async-io <- executor`, and `async-io <- simulation`. `async-io` and `executor` are each
usable without `uring`, and `uring` without the executor (a checked rule,
`tools/check-deps/rules.json`).

## Shared conventions

- **The operation owns the buffer.** A backend holds an operation's lease in a slot of
  its own (`io::op_table`) until the terminal completion; a cancelled or abandoned
  operation is reclaimed only then, and a stale completion is recognized by its
  generation.
- **Completions come from `poll()`.** An I/O source delivers its completions when the run
  loop polls it (`io::event_source`), and the loop idles in the one source that blocks
  (`io::blocking_event_source`).
- **A contract suite per concept**, under `include/vtr/io/testing/`: a new
  implementation passes it before it is used.
- Names: `async-io` is namespace `vtr::io` with include path `<vtr/io/...>`,
  `executor` is `vtr::exec` (`<vtr/exec/...>`), `simulation` is `vtr::sim`
  (`<vtr/sim/...>`). `when_all` is `vtr::when_all` (`coro`), `when_any` is
  `vtr::exec::when_any`.
