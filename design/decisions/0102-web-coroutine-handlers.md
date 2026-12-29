# 0102: Coroutine handlers: http's awaited kind, web's handler_task in the request arena

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-17)
- Date: 2026-12-14
- Phase: 12d
- Governs: `libraries/net/web/`, `libraries/net/http/`, `libraries/net/http2/`,
  `libraries/net/http3/`

## Context
A route handler must be able to await I/O before it answers (the hello-web example fetches
the time from an upstream through the `http` client). `http` had two handler kinds: a
buffered call, which cannot suspend, and a streaming coroutine, which writes its response
in pieces, so a throw after the first flush is a reset. `web`'s router has one await site
to offer (`.claude/rules/code.md`: Clang copies an elided callee's frame into its caller
once per call site), and under Clang an awaited `vtr::task` is elided into its awaiter
(decision 0096 item 5): a handler awaited by the connection would live in the
connection's frame for the connection's life, sized for the largest route. The plan item
fixed the elision choice (a task type without the attribute whose promise allocates from
the request's arena) and the router's shape (bind, then build the task; one await after
`match`; the response buffered until the task completes; nothing for a table without
coroutine routes). Left open: where the buffered-coroutine kind lives.

## Alternatives
- **In `web`, over `http`'s streaming kind.** The router would read the whole body itself
  (into the arena), build an `http::request` and an `http::response` buffer of its own,
  and write the finished response through the stream. It duplicates the buffered kind's
  body reading, response buffer, head writing, forwarding and pipelined holding, needs
  `http`'s internal constructors, and the router becomes a coroutine with a frame of its
  own in the connection's.
- **In `http`, as a third kind** (chosen). The buffered path's request and response stay
  as they are; the call returns an awaitable, which the connection awaits from one site.
  The cost is in the instantiation that uses it: one more coroutine
  (`respond_awaited`) holding the request, the response and the awaitable across the
  await.
- **The router as a coroutine awaiting the handler** (`task<void> operator()`). A frame
  for the router per request, elided into the connection's under Clang. Returning an
  awaiter that holds the handler's frame instead costs no frame at all.
- **The frame's allocator found by a global** ("the current request's arena", set around
  the handler's call). Invisible state, per core; the arena is already one of the
  handler's parameters wherever it builds text that outlives the frame.

## Decision
- **1. The awaited kind is `http`'s.** A buffered handler whose call operator returns an
  awaitable (`http::awaited_result`) is awaited from one site before anything is sent; the
  response stays in the response buffer until then and is sent as the buffered kind's;
  what the await throws is the boundary's 500 before the head. `http` names no task type:
  any awaitable will do, and an elidable one is the caller's hazard (documented).
- **2. The router returns an awaiter, not a coroutine.** With a coroutine route in its
  table, `router::operator()` matches, binds and builds the handler's task synchronously
  and returns a `web::awaited_response` that owns the frame; awaiting it runs the handler
  and writes its result with the plain path's writer. Without one it returns `void`, and
  none of this is instantiated.
- **3. `web::handler_task<T>` allocates its frame from the request's arena**, found among
  the handler's parameters (`web::arena&` or `const http::request&`: one is required, a
  compile error otherwise); it has no elision attribute and no `co_await` of its own. A
  frame the arena cannot hold is a 500 value (`get_return_object_on_allocation_failure`);
  the binding's arena mark is rewound. The frame is freed with the arena.
- **4. A coroutine handler takes captures and queries by value** (a compile error
  otherwise); a `web::arena&` it binds is a handle allocated in the arena, so it outlives
  the router's call.
- **5. The route of a throw is recorded at the rethrow.** Other requests run while a
  handler waits, so the router's running route is set again just before the await
  rethrows, and `on_failure` names the route that threw.
- **6. The connection's stop reaches the handler** through `http::request::stop()`, bound
  as an `io::cancel_token` parameter.

## Decision (amendment, 2026-12-14, proposed): the taken arena and the peer's drop
After the adversarial review of `web` (`plan/reviews/2026-12-14-web.md`). A coroutine
handler that took the arena into a local gave it back when its body ended, while its frame
(in that arena) still ran to `final_suspend`: a use after free under ASan. And a peer that
dropped left a slow handler running to its end, holding a connection slot, an arena and a
response buffer each.
- **7. The arena outlives the frame.** For a coroutine handler that binds the request, the
  router takes the arena into an object it makes in that arena (`detail::frame_arena`, an
  arena source over the one arena) and gives the handler the request with the arena held
  through it (`http::request::with_arena`). A holder the handler takes and gives back
  while its frame lives keeps the arena; after the frame is destroyed the arena returns
  to the request (`http::request::return_arena`) and goes back when the request ends. A
  holder kept past the frame gives it back itself. Alternatives: refusing `take_arena()`
  from a coroutine handler (a flag in every request, and no way to keep the head past the
  response), or the connection deferring the release (it cannot see a router called
  outside a server).
- **8. The peer's drop reaches the handler.** While an awaited handler's request (body
  or not) waits, the connection reads its buffer's spare room (`connection::watch_peer`,
  one more frame from the connection's allocator): the peer's end of stream or a failed
  read requests the handler's stop, which joins the server's (`http::request::stop()`).
  The watch reads body bytes into the buffer for the handler without taking them away
  and keeps watching while the body is incomplete; a body reader pauses the watch before
  a read and restarts it after, so one read is outstanding. A pipelined request after
  the body (buffered or read) ends the watch and stays for the next request. A failed
  read leaves the buffer, and the body borrowed from it, intact. A client that
  half-closes after its request is taken for gone, as nginx takes it; its answer still
  goes out. `detach()` is refused while a read is outstanding. A buffered table
  instantiates none of it. (Amended at implementation in phase 12i: item 8 first applied
  to requests without a body.)

## Consequences
- The connection's frames are the same whatever the handlers hold; the arena source must
  be sized for the largest handler's frame, and a handler's awaited `vtr::task` callees
  come from coro's default pool under GCC (elided into the handler's frame under Clang).
- Responses of coroutine handlers are buffered: a handler that wants to stream uses the
  streaming kind directly (no `web` routing for it yet).
- An `http2` server does not await the router: it takes plain tables only.
- Revisit if a handler needs its frame from another allocator, or a router needs to
  stream.

## Evidence
- `web_serve_test` (2026-12-14): a router whose handler holds 4 KB across its wait and one
  whose handler holds nothing take the same connection frames: GCC 14 `-Og` 12 frames,
  5,224 B, the largest 1,032 B; Clang 20 `-O2` one frame of 6,656 B (every connection
  coroutine elided into it). The 4 KB is in the arena (328 B against 4,408 B used under
  GCC, 288 B against 4,376 B under Clang).
- `tests/frames_awaited.json`: `respond_awaited` is 1,080 B under GCC (the response, 384 B,
  the promise's `reply`, the awaitable) and 936 B under Clang.
