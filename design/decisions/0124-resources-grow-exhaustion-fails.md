# 0124: Resources grow; exhaustion fails at once

- Status: accepted (the owner, 2026-12-21)
- Date: 2026-12-21
- Phase: 11b
- Governs: `libraries/io/async-io/`, `libraries/core/pools/`, `libraries/core/coro/`,
  `libraries/core/core/`, `libraries/core/allocators/`, `libraries/core/arena/`,
  `libraries/io/executor/`, `libraries/io/simulation/`, `hal/linux/uring/`, `hal/hyperv/`,
  `hal/windows/iocp/`, `hal/windows/ioring/`, `hal/windows/rio/`, `libraries/net/http/`,
  `libraries/net/http2/`, `libraries/net/http3/`,
  `libraries/net/qpack/`, `libraries/net/quic/`, `libraries/net/mdns/`, `libraries/net/dns/`,
  `libraries/formats/json/`, `libraries/net/web-json/`, `platforms/web-host/`, `examples/hello-web/`, `examples/https/`, `examples/web-app/`,
  `plan/rules.md`

## Context

Decisions 0120 to 0123 made selected receives, the HTTP server and the web hosts wait for
a free buffer, under the I/O contract's wording that `no_buffer_space` is exhaustion "the
caller waits (io::pause_until) and retries" (0096 item 4.4) and `plan/rules.md`'s "running
dry is back-pressure". The owner (2026-12-21): no part of the library waits for a buffer
to become available; when none is, the system is out of RAM, and the answer is a 503.
io_uring's buffers and tables grow as needed. A tree-wide audit of caps found the waits
were workarounds for fixed sizes: uring's compile-time op table (`sized_ring<1024>`, a
hidden connection ceiling), the provided-buffer ring's 64 entries, HTTP bodies and
responses held to one pool buffer, HTTP/2's compile-time connection storage, and fixed
native-stack tables.

## Alternatives

- Keep the waits as an option (0123): rejected by the owner; it is code and frame size
  spent to hide a cap instead of removing it.
- Fix each cap where found, keeping the doctrine: rejected; the doctrine keeps producing
  new waits.

## Decision

- **1. Resources grow.** Pools, arenas, operation tables, buffer rings and other
  per-load tables take memory on demand from the page provider until the system is out of
  memory. Nothing has a ceiling or compile-time size of its own that load can reach.
- **2. Only configured protocol limits bound work.** Connections, streams, header and body
  sizes, windows and timeouts are run-time configuration, enforced by the protocol and
  server code (`plan/rules.md`, "Pools do not limit; protocol limits do").
- **3. Exhaustion fails at once.** *Replaced by 0295 (the owner, 2027-01-01): out of memory
  is a crash.* Out of memory is a value for the one operation that met
  it (`no_buffer_space`, a refusal, a 503, RST_STREAM), never a wait or a retry loop; a
  coroutine frame that cannot be allocated fails its spawn, not the process. Amends 0096
  item 4.4: `no_buffer_space` is no longer exhaustion the caller waits out.
- **4. The waits go.** 0120, 0121's waits, 0122 and 0123 are superseded: their wait paths,
  `web::buffer_waits`, the release-notifying pools and the capacity-recovery machinery are
  removed, replaced by growth. 0119's ownership rules stay; its waits for a source go.
- **5. Order.** In M5 (phase 11b): the rule text, removing the waits, growing uring's op
  table and buffer ring, frame allocation failure as a 503, and HTTP bodies and responses
  beyond one buffer. In M6 (phase 12h, first): HTTP/2 connection storage and the native
  stack's fixed tables sized at run time or grown. Amends 0113 item 15, whose fixed ARP,
  lent-range and queue sizes fall under item 1.

## Consequences

Fewer mechanisms: no release notification, no starved-receive recovery, no host option.
A Linux host is bounded by its connection limit, not by a 1024-slot table. Every review
checks designs against items 1 to 3, not only cost: a wait, a retry loop or a
compile-time size is traced to its cap.

## Evidence

The caps audit of 2026-12-21 (main at 1061b42c): `hal/linux/uring/include/vtr/uring/ring.hpp`
(`sized_ring`), `libraries/io/async-io/include/vtr/io/concepts.hpp` (the retry wording),
`libraries/core/coro/include/vtr/coro/frame.hpp` (the frame panic),
`libraries/net/http/include/vtr/http/detail/server_head.hpp` and `handler.hpp` (one-buffer
bodies and responses), `libraries/net/http2/include/vtr/http2/connection.hpp`
(`connection_storage`).
