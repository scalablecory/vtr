# 0123: An application asks its host to wait for HTTP buffers

- Status: auto-accepted (decided by Claude under the active M5 delegation)
- Date: 2026-12-21
- Phase: 11b
- Governs: `platforms/web-host/`, `examples/hello-web/`, `examples/web-app/`,
  `tests/hello-minimal/`, `plan/phase-11b-io-model.md`, `plan/adhoc/m5-app-source-cost.md`

## Context

Decision 0122 gives the HTTP server a waiting form, chosen by the stream it is given. The
composition roots still refuse at once: 503 when the request pool is empty, a 503 or a
failed write when the response pool is. A root that waits needs pools that announce a
release, a listener that carries their sources, and settings that keep the server's other
deadlines meaningful. It also costs code and larger connection frames in every image that
has it, wanted or not.

## Decision

- **1. An option of the application.** `web::buffer_waits{}` among the options of
  `web::run` selects waiting on the Linux, UEFI and simulated hosts, for HTTP/1.1 over
  plain TCP and over TLS. Without it an image has the sections, sized symbols and frames
  it had before the option existed, and a Linux program none of its code.
- **2. Off by default.** Waiting costs an image code and each connection a larger frame
  (Evidence), and it turns a refusal the client sees at once into one that takes up to a
  whole deadline, holding a place under the connection limit meanwhile. It is worth that
  where memory comes back within the deadline, which the application knows and the host
  does not.
- **3. The response's time.** With sources, a response's `write_timeout` also covers the
  wait for its buffer and a body its handler pulls (decision 0122 item 3). A host that
  waits therefore gives it `body_timeout` plus the `write_timeout` it would otherwise
  have, so a stalled upload still ends with 408 at `body_timeout`.
- **4. An application's own `write_timeout`.** It is kept as given when it is longer than
  `body_timeout`. One that is not panics at start, naming the option and both settings:
  the host neither changes it silently nor serves with a 408 that cannot happen.
- **5. What wakes a waiter.** A request or response buffer given back, of either pool,
  since a slab one gives back may be the pages the other was refused. Nothing else: pages
  that TCP buffers, request arenas, coroutine frames, TLS slots or the platform give back
  are not announced, and no timer looks for them. With no such buffer outstanding a
  connection can wait to its deadline although pages came back. A test pins this.
- **6. A wait that runs out.** The connection closes without a response and counts in
  `timeouts`, not in `no_buffer`. Its request was never read, so on a kernel's TCP the
  client can see a reset.
- **7. HTTP/2.** A connection that ALPN takes to HTTP/2 keeps its own behaviour, trying
  again every `accept_backoff`, and the host's original `write_timeout`.

## Consequences

- An application that selects it trades the 503 for a close when the wait runs out. A
  client that retries on 503 only must also retry on a close.
- `web::test_services` keeps the host's ordinary pool; what it gives back wakes nobody.
- The web application over kernel sockets (`examples/web-app/linux_sockets.cpp`), which
  has no host's `run`, selects it with the same parts (`web_host::waiting_buffers`,
  `waiting_config`). Its TAP, kernel GEM and Raspberry Pi compositions and its UEFI images
  do not select waiting.
- Revisit item 5 if the page heap gains a release hook, and item 2 if the frames shrink.

## Alternatives

- **On by default.** Every image pays the code and the frames, for a condition most never
  meet.
- **A fixed, longer `write_timeout`.** Right only for the default `body_timeout`; an
  application that raises that loses its 408.
- **Polling for pages while waiting.** Closes item 5's gap at the price of recurring work
  exactly when memory is out, which decision 0120's sources exist to avoid.
- **Answering 503 when the wait runs out.** It needs the buffer that could not be had.

## Evidence

[The cost and test report](../../plan/adhoc/m5-app-source-cost.md): each root, the images
with and without the option, the connection frames, and the tests in the simulated host,
on Linux and under QEMU.
