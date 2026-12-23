# 0114: One arena type

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-17)
- Date: 2026-12-16
- Phase: 12h (12g until 2026-12-17), item (j) ("One arena type"); replaces 0100 items 4,
  5, 8 and 9 and 0113 item 10 once built
- Governs: `libraries/core/arena/`, `libraries/core/allocators/`, `libraries/core/pools/`,
  `libraries/net/http/`,
  `libraries/net/http2/`, `libraries/net/uri/`, `libraries/net/web/`,
  `libraries/net/web-json/`, `platforms/web-host/`, `examples/`, `showcases/hello-web.md`

## Context

The owner (2026-12-16, `plan/rules.md`, "Per-request arenas"): arenas are not type-erased,
"bumping a pointer is too cheap to introduce extra overhead. the inlining potential is
too great to miss out on"; and "an arena should be a single type. an arena itself does not
need a template parameter. and similarly, whatever uses an arena should really only use
the single arena type. there doesn't need to be more than one. the arena should pull from
the buffer pool when it can allocate pages of a specific length, otherwise it should
allocate from the general-purpose heap allocator if it needs something even larger. ...
the arena should be designed so its fast path is 100% inlinable while its slow path
(allocating a new page) is in a .cpp, ideally." Taking field entries in blocks may come
in addition. The rules beside it bind this design too: pools and arenas have no ceiling of
their own, protocol limits bound memory (2026-12-15); memory comes from pages on demand
(0113); the heap is a base feature (0113 item 16); bodies stream.

What the tree has (main, 2026-12-16):

- `span_arena` (one caller span, mark and rewind), `arena<Source, Sync>` (the allocator
  family's chunk bump, 0040, which `default_pool` uses for its per-CPU chunks),
  `arena_operations` (typed `make`, `make_array`, `copy`), the `arena_allocator` and
  `arena_source` concepts, `arena_ref` (erased by a table of three function pointers),
  `owned_arena` (a lent arena, erased, move-only), `arena_handle` (`web::arena`, 0100 item
  8: a non-movable object over an `arena_ref`), `block_arenas<A>` (span arenas over
  blocks of `A`; `http::default_arenas` and `http2::default_arenas` are one each, a block
  of the worst case: 98,880 bytes per request in hello_web, where the largest use is
  4,160), and `testing/arenas.hpp` (`failing_arena`, `test_arenas`, 0100 item 9).
- On the io-prototype branch, `spill_arena<Runs, Heap>`: a span arena over a block that
  spills a request the block cannot hold to a run of its own.
- Users, by component (`git grep` of the names above): `http` (the parser's public
  functions and `src/parser.cpp`, the client, the pipeline, the server's `Arenas`
  parameter through `server_head.hpp`, `server_body.hpp`, `server_response.hpp`,
  `http::request`'s `arena()`, `take_arena()`, `with_arena()` and `return_arena()`,
  `testing/entries.hpp`, the benchmark, the fuzz target, `http_entries_test`); `http2`
  (the server's `Arenas` parameter and its stream's `owned_arena`, the client's
  `arena_ref`, `http2_adapter_test`); `uri` (`decode`, `resolve`, `normalize` and their
  `.cpp`, tests, fuzz, benchmark, example); `web` (`web::arena`, `bind.hpp`,
  `detail/invoke.hpp`, `handler_task.hpp`'s `frame_arena`, `router.hpp`, `fetch.hpp`,
  `respond.cpp`, eleven test files, two fuzz targets, the benchmark, the example);
  `web-json` (`json.hpp`, test, fuzz, benchmark, example); `json` (a comment);
  `web-host` (`https.hpp`, `self_signed.hpp`); `examples/` (hello-web's `hello.cpp`,
  `now_json.hpp`, `memory_test.cpp`, `twin_https.cpp`, `events_app.cpp`;
  `hosted-http-client`, `https`, `multicore-http`, `reverse-proxy`);
  `benchmarks/compare/http-parser`; `coro`'s test (the family arena); `allocators` itself.

Measured (io-prototype step 4, a 480-byte browser head with 13 fields, linux-clang): an
allocation through `arena_ref` costs about 27 instructions, 5 of them the erasure and 22
`span_arena::allocate` (a power-of-two assert, an align-up of the absolute address, a
bound check, a high-water store); a bare bump inlined made the parse pay; taking the
parser's entries in batches paid under every arena form.

## Alternatives

- **A template parameter or a concept** (`template <arena_allocator A>`), the inlining
  without erasure: refused by the owner's direction (no template parameter, no concept).
  It would also make every non-template boundary (`parser.cpp`, `percent.cpp`,
  `respond.cpp`) pick one type anyway.
- **One erased handle** (`arena_ref`): refused by the owner; measured above.
- **A fixed block per request** (`block_arenas`, today): the worst case reserved per
  request (98,880 bytes for 64 to 4,160 used), a ceiling of the arena's own, and 431 for a
  head that a larger block would have held. Refused by "pools unlimited, limits
  elsewhere".
- **`spill_arena`** (a block plus spills): two templates (`Runs`, `Heap`) and a source
  type; its mark keeps a spill made at the mark's position too long. Its tiers are the
  owner's (a page, else the heap), so this design keeps them and drops the templates.
- **Pages from the page heap directly** (`alloc::pages`), no buffer pool: the owner names
  the buffer pool; a pool also gives a composition a count to watch and the 0113 growth
  and give-back without a second policy. The arena keeps taking pages from a buffer pool
  it is given; the hosts give it none, as a buffer pool cannot grow (the owner's answer
  under "Open questions" says how their pages come from the heap instead).
- **Allocation failure as a throw** inside `allocate`: callers would lose the null
  check, but the parser and the server's head path are `noexcept` line-rate code that
  answers exhaustion with a status, and decision 0096 item 4 keeps exhaustion that can be
  waited out a value. Kept as a value (item 2).

## Decision

- **1. The class and its inline fast path**: one concrete, non-template class,
  `vtr::alloc::arena`, in a new component libraries/core/arena (`vtr::arena`,
  include/vtr/arena/arena.hpp, src/arena.cpp; it depends on `allocators`, `pools` and
  `buffer`, so neither `allocators` nor `pools` needs the other for it). Single owner, one
  core, neither copied nor moved. Its fields, seven words (56 bytes on 64-bit targets, 28
  on 32-bit):

  ```cpp
  class arena {
  public:
    static constexpr std::size_t fast_align = 16; // a page's room ends on this boundary

    // `n` bytes aligned to `align` (a power of two), or nullptr when the memory refuses
    // (item 2). Inline: a constant alignment of at most fast_align is the bump below.
    [[nodiscard]] VTR_ALLOC_FORCE_INLINE void*
    allocate(std::size_t n, std::size_t align = alignof(std::max_align_t)) noexcept {
      if (!__builtin_constant_p(align) || align > fast_align)
        return allocate_slow(n, align); // asserts a run-time alignment there
      if (!is_pow2(align))              // a constant: folds away, or always panics
        vtr::panic("arena alignment");
      const auto c = reinterpret_cast<std::uintptr_t>(cur_);
      const std::uintptr_t at = (c + (align - 1)) & ~(align - 1);
      // end_ is aligned to fast_align and cur_ <= end_, so at <= end_: no wrap.
      if (n > reinterpret_cast<std::uintptr_t>(end_) - at) [[unlikely]]
        return allocate_slow(n, align);
      cur_ = reinterpret_cast<std::byte*>(at + n);
      return reinterpret_cast<void*>(at);
    }
    // make<T>, make_array<T>, copy(text): as arena_operations today (trivially
    // destructible types only), over allocate.
    ...
  private:
    void* allocate_slow(std::size_t n, std::size_t align) noexcept; // src/arena.cpp

    std::byte* cur_;        // the next free byte of the current page
    std::byte* end_;        // the end of its room, aligned to fast_align
    block* current_;        // the current page's header; nullptr before the first
    block* blocks_;         // every block held, pages and heap runs, newest first
    std::size_t retired_;   // bytes handed out from blocks that are not current
    std::size_t peak_;      // the largest used() seen at a rewind, reset or release
    arena_memory* memory_;  // what the slow path draws from (item 2); never null
  };
  ```

  Alignment needs no assert on the fast path: a constant alignment's check folds at
  compile time (to nothing, or to a panic for a constant that is not a power of two), and
  a run-time alignment goes out of line, where it is checked. `make<T>` passes
  `alignof(T)`. An empty arena's `cur_` and `end_` both point at a static 16-aligned
  sentinel, so a zero-byte allocation returns a valid pointer and any other reaches the
  slow path; nothing else tests for "no page yet". Measured (Evidence): 12.0 instructions
  per allocation on clang (12.7 on gcc) in the probe's loop, against 15.3 (13.7) for the
  bare offset bump, 18.8 (17.2) for `span_arena` inlined and 35.4 (33.8) through
  `arena_ref`. The inlined path is 9 instructions for a 32-byte entry at alignment 8 (two
  loads, add, and, subtract, compare, branch, add, store) and 5 for text at alignment 1
  with the fields already in registers. The class satisfies the family's
  `allocation_source` (an `allocate(n, align)` of two `size_t`), which the migration uses
  (item 9).

- **2. The slow path, in src/arena.cpp**: `arena_memory` is what an arena draws from,
  one concrete struct (no template, no virtual), made once by the composition per core
  and outliving its arenas:

  ```cpp
  struct arena_memory {
    vtr::buffer_pool* pages = nullptr; // pages; null: pages from the heap too
    std::size_t page_bytes = 4096;     // with no pool; else the pool's buffer_size()
    // The general-purpose heap: alloc::default_pool unless a test sets them.
    void* (*take)(void* ctx, std::size_t bytes, std::size_t align) noexcept =
        default_take;
    void (*give)(void* ctx, void* p, std::size_t bytes, std::size_t align) noexcept =
        default_give;
    void* ctx = nullptr;
    bool keep_spare = true;            // keep one heap page given back for the next take
    arena_stats stats{};               // item 5
    spare_page spare{};                // that page; given back when this is destroyed
  };
  ```

  The two function pointers are called only on the slow path, once per page or run: the
  owner's objection was to an indirection per bump, which this has not. Every block (a
  page or a heap run) starts with a header, rounded up to `fast_align` (48 bytes on
  64-bit targets, 32 on 32-bit): the block before it in `blocks_`, how to give it back
  (the lease's `release_fn` and context for a page, from `lease::detach()`; the memory's
  `give` for a run), its size, and the bytes held by it and every older block, so that
  `held()` is the newest header's and needs no field of the arena. The page size is the
  pool's `buffer_size()`, read at run time (the owner, 2026-12-16: "Arena pages can come
  from a configurable pool size"); nothing in the arena assumes 4 KiB.
  - A request that fits an empty page's room (`page_bytes` less the header, at its
    alignment) takes a page: `pages->try_acquire()`, detached into the header. The new
    page becomes current only when its room left after the request is more than the
    current page's; otherwise the current page stays current and the new page holds that
    request alone. A page from a fixed pool (today's `buffer_pool` over a span) and from a
    growing one (0113 item 7) are the same to the arena.
  - A larger request, or a page the pool refuses, is a run from the heap of exactly
    header plus request plus the padding its alignment needs: `take(ctx, bytes, align)`,
    `default_pool` by default (its buckets up to 32 KiB, tracked pages above). A run never
    becomes current. With no pool, pages are runs of `page_bytes` from the heap; with
    `keep_spare`, the first heap page an arena gives back while the memory keeps none is
    kept as its spare, and the next arena's first page is that spare (0113's one spare,
    so a request takes and gives its page without the heap and an idle connection holds
    none). A spare kept under other hooks or another page size goes back, not out.
  - Both refusing is `nullptr`, counted in `stats.refusals`. A value, not a throw
    (decision 0096 item 4: exhaustion the caller can wait out, since memory comes back as
    other requests end; `buffer_pool::try_acquire` is the same). The arena has no
    ceiling, so a refusal means memory is short: `http` and `http2` answer it 503 and
    count it (today a full block answers 431, and HTTP/2's "no arena" 503); 431 stays for
    a head over `limits.max_head`, which the parser refuses before allocating. `web`
    keeps raising `out_of_space` where it does today.
  - `release()` (and the destructor) gives back every block, newest first, and leaves
    the arena empty and usable; `reset()` is `release()`. Nothing is kept across
    requests: an idle keep-alive connection holds no page. The release loop reads each
    header before giving its block back and touches no field of the arena after the
    first give, so an arena may live in one of its own blocks (web's frame, item 4).
  - `adopt(arena& from)`: this arena, empty and on the same memory (asserted), takes
    `from`'s blocks and position whole; `from` is left empty. No byte moves, so pointers
    into the blocks stay valid. This is how ownership of a request's memory changes
    hands (item 4).
  - An arena over a caller's room: `arena(std::span<std::byte> room, arena_memory*
    more = nullptr)` makes the room its first block, with a header whose give-back does
    nothing, and draws from `more` after it (none: a refusal; the arena's memory is then
    null, the one case it is). `release()` keeps the room, empty, so the arena can be
    used again over it. This replaces `span_arena`
    where a caller has scratch (the server's stack scratch for a held response's head,
    the pipeline's lease, the examples' 1 KiB rooms); `arena::header_bytes` is the
    header to add to such a room.

- **3. Marks and rewind**: `mark()` returns a `position` (`blocks_`, `current_`, `cur_`,
  `retired_`: four words, a plain value). `rewind(position)` folds `used()` into `peak_`,
  gives back every block newer than the position's `blocks_` (pages and runs alike, the
  newest first), then restores `current_`, `cur_`, `end_` (from the current block's
  header) and `retired_`. A page taken after the mark but not made current, and a run,
  are newer blocks and go back; allocations made in the current page after the mark are
  dropped by `cur_`. Every arena rewinds (today's concurrent `arena<>` gave marks that
  rewind nothing), so `rewind` returns nothing. A position is valid until a rewind to an
  earlier one, `release()`, `reset()` or `adopt`; rewinding to a position the arena has
  already passed back over is a contract violation (asserted, off the fast path). As
  today, nothing made after a mark may be used after a rewind to it.

- **4. Lifetime and ownership**: the arena is an object its owner places and never moves
  while anything refers to it; whoever holds the object decides when its memory goes
  back. Code that allocates takes `alloc::arena&`.
  - `http`: the connection holds one `alloc::arena` (a member of the connection object,
    built on the `arena_memory&` its composition gives; when it gives none, one the
    server makes with no pool, pages of `page_bytes` from `default_pool`), released when
    each request ends. The `Arenas` template parameter, `default_arenas`, `held_arenas`
    and the `arena_source` they carry are removed from `connection`, `serve` and
    `server`. `http::request::arena()` returns `alloc::arena&`;
    `take_arena(alloc::arena& into)` makes `into` adopt the request's memory (the
    handler's object, which may outlive the request), and the holder releases what it
    took; `with_arena(alloc::arena& holder)` is the request with its arena in `holder`.
    `return_arena` is removed rather than changed: its one caller, web's `handler_task`,
    adopts the request's pages into its frame arena and never gives them back.
  - `http2`: each stream context (`stream_ctx`, in the connection's fixed `ctx_` array,
    which never moves) holds one `alloc::arena` in place of its `owned_arena`, released
    when the stream ends.
  - `web`: `web::arena` becomes an alias of `alloc::arena`, so handler signatures
    (`web::arena&`) keep their spelling and receive the request's arena itself;
    `arena_handle` and the router's copy of it in the arena go. A coroutine handler's
    frame is still made in the request's arena (`handler_promise_base::operator new`
    takes it from the argument that holds it: `web::arena&` or `const http::request&`).
    `frame_arena` keeps its rule (a handler that takes the arena and gives it back while
    its frame lives keeps it; the arena goes back after the frame ends) with an
    `alloc::arena` object of its own, made in the arena, adopting the request's memory:
    the self-held case of item 2's release.
  - The `.cpp` boundaries and what each takes: `http/src/parser.cpp`
    (`head_parser::feed`, `parse_response_head`, `take_entries`, `copy_fields`, ...:
    `alloc::arena& entries`), `uri/src/percent.cpp` (`decode(..., alloc::arena&)`),
    `uri/src/normalize.cpp` (`resolve`, `normalize`), `web/src/respond.cpp`, and
    the arena's own src/arena.cpp. The template boundaries take the same reference:
    `http::client::receive(alloc::arena&)`, the pipeline's `receive` and
    `wait_continue`, `http2::client_response::arena` (an `alloc::arena*`),
    `web::fetch`'s `into`, `web/detail/invoke.hpp`'s binders, `router::grow`,
    `web::json`'s strings, `web_host::self_signed`'s scratch.

- **5. Peak and usage**: `used()` is `retired_` plus the current page's bytes handed out
  (`cur_` less the page's start), computed when asked; `held()` is the bytes of the
  blocks held, headers included, kept by the slow path and rewind. `peak()` is the
  largest `used()` the arena has had, exact: `used()` only falls at a rewind, reset,
  release or `shrink`, each of which folds it into `peak_` first, and `peak()` folds the present
  one. The memory's `arena_stats` (pages and runs taken and given, refusals, the
  largest `used()` and `held()` any arena reached, arenas released) are written only by
  the slow path, rewind and release, never by the bump. `hello_web_memory` reads a
  request's peak from its connection's arena, or the memory's stats reset between
  requests, in place of its wrapping source; its table gains pages and runs in place of
  "Arena blocks".

- **6. Test fault injection without a second type**: a test gives the arena an
  `arena_memory` of its own, vtr/arena/testing/memory.hpp's `test_memory` (a holder
  of an `arena_memory` and its counters, not an arena), whose `take` and `give` count
  blocks, fail the k-th take (`fail_at`), refuse every take (`none`), refuse a take
  while `max_live` blocks are out, and overwrite a block with 0xdd before freeing it.
  With `pages = nullptr` and `page_bytes = 0` no request fits a page, so every
  allocation of one byte or more is a run of its own: the k-th take is the k-th
  allocation, and `fail_at = k` fails exactly the site today's `test_arenas` fails. What
  each test keeps and loses:
  - `http_entries_test` ("a full arena at each allocation site ..."), the web tests and
    the web and web-json fuzz targets keep their per-site loops. The site count comes
    from a clean run's `takes`, not a constant. A zero-byte allocation (`make_array(0)`)
    no longer counts as a site and cannot fail; none of today's sites relies on its
    failing. The expected status of a refused site changes from 431 to 503 (item 2).
  - `returned == lent` becomes `gives == takes` (everything given back), a stricter
    check; the count of arenas lent becomes `stats.arenas` (arenas that held a block and
    were released). The poisoning stays. `test_arenas::stray` is unused today and goes.
  - `none` (HTTP/2's "no arena" 503) is `test_memory::none`; `at_once = 1` (an arena
    given back while its response is still sent) is `max_live` at the request's block
    count in page mode (`page_bytes` large enough for the request, one block each).
  - `failing_arena` (uri, h2 client tests) is an arena over `test_memory`.
  - Lost: failing an allocation that fits the current page while a later one in the
    same page succeeds, in page mode. Every site still fails in run mode, which is what
    the site loops use; no code path depends on which allocation of a page fails.

- **7. Batching**: a caller that knows how many entries it needs takes them in one
  allocation (`make_array<T>(n)`, as the parser does after counting a head's lines). One
  that does not (a request builder adding fields one by one) takes a block of entries,
  starts the next block twice as large when it fills, and links or copies the blocks;
  `arena::extend(p, old_bytes, new_bytes)` grows the newest allocation in place when
  nothing was allocated after it and the page has room (inline: one compare and a store),
  so the copy is rarely needed. `arena::shrink(p, old_bytes, new_bytes)` is its converse:
  it gives back the newest allocation's tail in place under the same condition (else
  returns false and changes nothing), so a builder may reserve entries generously and
  return the rest when it finishes. This is in addition to the bump and needs no second
  type.

- **8. Freestanding and pay-for-use**: `arena.hpp` and `arena.cpp` name no OS, device or
  hypervisor: the page comes through `buffer_pool` and the heap through `default_pool`
  (allocators), both freestanding. On Cortex-M and RV32 (one region, 0113 item 6) the same
  code runs: the header is 32 bytes, the fields 28, `fast_align` stays 16, and the fast
  path is the same arithmetic on 32-bit words (an RV32 build of the probe's class compiles
  to the bump in 6 instructions at alignment 1). A program that names no arena links
  nothing of it (a static library, no global object, no initializer). On hello_web the
  code is expected to stay within about 2 KiB of today: each inlined allocation site grows
  by about 15 bytes (the bump against an indirect call), on about 20 source sites and
  their instantiations in `http`, `uri`, `web` and `web-json`; the slow path adds about 1
  KiB; the erased tables, `owned_arena`'s moves, `block_arenas` and the `Arenas`
  parameter's instantiations go. Memory falls: a request holds the pages it uses (one 4
  KiB page for every route in the showcase's table but `/ntp`, whose 4,160 bytes take a
  page and a run) instead of a 98,880-byte block. The code step measures both with
  `footprint.py diff --symbols` on kvm-x86_64 and qemu-aarch64.

- **9. Migration order**, each a commit that builds and passes on its own:
  1. libraries/core/arena: the class, `arena_memory`, `arena_stats`, src/arena.cpp,
     testing/memory.hpp, its tests (the fast path, pages kept current or not, runs,
     refusals, rewind across pages and runs, adopt, a self-held release, peaks, a
     caller's room), its mutation spec, a benchmark with the probe's cases, a footprint
     gate. No user changes.
  2. The servers, with their users: `http::connection`, `serve` and `server` (the `Arenas`
     parameter, `default_arenas`, `held_arenas` removed; an `arena_memory&` given, or the
     server's own), `http::request` (`arena()` returns `alloc::arena&`; `take_arena` and
     `with_arena` take `alloc::arena&`; `return_arena` is removed), `http2`'s server and
     stream contexts, `web`'s `frame_arena` and `handler_task`, the 503 for a refusal;
     every composition that passed a source (hello-web's hosts, sims and tests, `https`,
     `multicore-http`, `reverse-proxy`) passes an `arena_memory`, the hosts' a new
     `arena_pages` of heap pages whose size is a host option (4 KiB by default), taken on
     demand with one spare kept (below); `test_arenas` users move to `test_memory`.
     `arena_ref` still compiles from `alloc::arena&` here (item 1's `allocation_source`),
     so the parser, uri and web's binders are unchanged in this commit. `owned_arena`,
     `arena_source`, `block_arenas` and `test_arenas` lose their last users and are
     removed. `hello_web_memory`'s table and the showcase are retaken.
  3. `web`, `web-json`, `web-host`: `web::arena` is `alloc::arena`; the binders,
     `router::grow`, `fetch`, `respond.cpp`, `json.hpp` and `self_signed` take
     `alloc::arena&` (they pass it on to `uri` and the parser, which still take
     `arena_ref`); `arena_handle` is removed.
  4. `uri`: `decode`, `resolve`, `normalize` and their `.cpp`, tests, fuzz, benchmark,
     example.
  5. `http`'s parser and clients: `parser.hpp`, `src/parser.cpp`, the client, the
     pipeline (its lease scratch an arena over a room), `server_response.hpp`'s stack
     scratch, `testing/entries.hpp`, `http_bench` (its heads retaken), `parser_fuzz`;
     `http2::client_response::arena`; `benchmarks/compare/http-parser`, the
     `hosted-http-client` and `https` examples, `twin_https.cpp`.
  6. `allocators`: `arena_ref`, `arena_mark`, `arena_allocator`, `arena_operations`,
     `span_arena` and `testing/arenas.hpp` removed with their tests and mutations;
     `arena.hpp` goes. The family's chunk bump (decision 0040) is already folded into
     `default_pool` as a detail with no public type,
     `pool_detail::chunk_carver<Source, Sync>` in `detail/chunk_carver.hpp` (done with
     step 1: `cpu_arena`'s state carves from it, the family's tests and benchmark reach it
     directly, the coro test and the example use public allocators), so `alloc::arena`
     names one type. The io-prototype branch's `spill_arena` is not brought to main; that
     branch takes this arena when it merges main.
  Each step greps the tree (agent, skill and rule files included) for the names it
  removes.

## Consequences

- Every allocation from an arena is an inlined bump with no erasure, in templates and
  `.cpp` files alike, and every user names one type.
- A request's memory follows its use (pages of its pool's buffer size, more as it asks) and has no
  ceiling of its own; the limits that bound a request bound its arena. A refusal is
  memory exhaustion, answered 503.
- The server templates lose a parameter; a composition gives an `arena_memory` (one per
  core) instead of an arena source.
- `arena_memory`'s function pointers are a second way to reach the heap besides
  `default_pool`'s static calls; they exist for the tests and cost one indirect call per
  page or run.
- A page taken for a request that leaves less room than the current page has holds that
  request alone until the arena is released: at most one page's tail is wasted per
  page-sized request, bounded by the request's own limits.
- 0100 items 4 and 5 (typed allocation and marks on every handle), 8 (`web::arena` as
  `arena_handle`) and 9 (the failing source) and 0113 item 10 (arena sources need no
  change) describe the code until step 6 lands; this record replaces them then.
- Revisit if a profile shows the slow path hot (pages too small for a route's use), or
  if a multi-core composition wants arenas that cross cores (today none does).

### Open questions for the owner

- The allocator family's `arena<Source, Sync>` is not a per-request arena: it carves the
  per-CPU chunks `default_pool` allocates coroutine frames from, concurrent and with an
  owner in each chunk header, which this class cannot be. Should it be renamed and kept
  public, or folded into `default_pool` as a detail with no arena name at all? Decided by
  Claude under the delegation (2026-12-16): folded into `default_pool` as a detail
  (step 6).
- Answered (the owner, 2026-12-16): "Arena pages can come from a configurable pool
  size." The hosts give arena pages a memory of their own (`arena_pages`) whose page size
  is a host configuration value; 4 KiB is the hosts' documented default (every route of
  hello_web fits one page but `/ntp`, whose 4,160 bytes take two blocks). The arena
  reads its page size from the pool or memory it is given, never a constant. The hosts'
  pages are not a `buffer_pool`: a buffer pool has a fixed count over memory given at
  its start, which the owner's direction that pools take pages on demand (0113) rules
  out for the hosts. Rather than make `buffer_pool` grow, `arena_memory` keeps one heap
  page an arena gave back as its spare (`keep_spare`, `spare_page`), 0113's one spare
  at the arena's level, and gives the others back to the heap at once; the heap takes
  chunks from the page source on demand and gives them back by 0113's policy. That is
  the smaller change (two fields and two short paths in `src/arena.cpp`, no new pool
  type), and the spare makes a request's page take and give a few tens of instructions
  (`first_from_spare` and `release()`'s short path). The arena still takes pages from a
  `buffer_pool` when a composition gives it one.

## Evidence

- The probe, `research/arena-fast-path/arena_probe.cpp` (2026-12-16, linux, `-O2`,
  callgrind through `tools/perf/insn.py`, 20,000 iterations): 16 allocations an
  operation (8 field entries of 32 bytes at alignment 8, 8 text copies of run-time size
  at alignment 1), the loop alone subtracted. Instructions per allocation, clang-20 then
  gcc-14: this design 12.00 and 12.72; the bare offset bump 15.25 and 13.66; `make<T>`
  (zeroing the entry) 15.06 and 14.72; `span_arena` inlined 18.75 and 17.16; through
  `arena_ref` 35.44 and 33.78. A consteval alignment type in place of
  `__builtin_constant_p` measured the same; the pointer-preserving padding (`cur_ +
  (-cur_ & (align - 1))`) one instruction more on clang. GCC at `-Og` folds the constant
  alignment too: the 32-byte entry's allocation is 9 instructions and a return.
- An RV32 compile of the class (`clang++-20 --target=riscv32-unknown-elf -march=rv32imac
  -O2`): the alignment-1 allocation is two loads, a subtract, a branch, an add and a
  store.
- hello_web's arena use per route: `showcases/hello-web.md`, "Where a request's memory
  comes from" (64 to 4,160 bytes per request, 98,880 reserved).
- io-prototype step 4's counts: `plan/self-reviews/2026-12-16-11b-io-prototype-step4.md`.
