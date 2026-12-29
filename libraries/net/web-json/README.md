# web-json

Status: experimental (0.1.0). Decisions 0108 (items 1 to 7), 0110 and 0255.

Names: target `vtr::web-json`, include `<vtr/web/json.hpp>` (in `web`'s include
directory), namespace `vtr::web`.

JSON in and out of `web`'s handlers: a type described for `json` (`json::fields` or
`json::members`) becomes a handler result answered as `application/json` and a handler
parameter read from the request body. It is an adapter of its own so that `web` never
depends on `json`: a program that does not include its header links no JSON code. It adds
no routing, negotiation or schema: Accept is not consulted, and what a body may hold is
its type's description. [USAGE.md](USAGE.md) shows it in use.

- A described `T` or a list of them (`std::vector<T>`, `json::bounded<T, N>`,
  `std::array<T, N>`, `std::span<const T>`) returned, alone or in `web::result` or
  `web::created`: 200 (or 201) `application/json`, written into the response buffer, and
  on into further buffers past it, with no intermediate document.
- A described `T` parameter (by value or `const T&`, one per handler, on POST, PUT or
  PATCH): read with `json::read`, its escaped strings and the elements of its
  `std::span`s in the request's arena, its `std::string`s, `std::vector`s and `std::map`s
  in the heap.
- `std::optional<web::problem> check() const` in the type, asked before the handler is:
  what it finds is a 422 in the form of the 400 below, so no handler sees a value that the
  type does not allow.
- `web::testing::ask` puts a request to a router without a network, for a test, with an
  `Authorization` field when a filter is to be tested.
- 415 for a Content-Type that is absent, not `application/json` or `*/*+json`, or with a
  charset other than UTF-8, and for a Content-Encoding other than `identity` (with
  `Accept-Encoding: identity`); 413 when the arena cannot hold the decoded strings; 503
  when the heap has no room for a container; 400 as an RFC 9457 `application/problem+json`
  body naming the first bad member by its RFC 6901 JSON Pointer.
- A result with no buffer left for it (out of memory), or that holds a NaN, an infinity or
  a string that is not UTF-8, is 500 with no body.
- `web`'s NTP clock as JSON (decision 0108 amendment A2): a reading (`web::reading`, a
  described `time_reading`: the RFC 3339 time, its quality, and from NTP the stratum,
  offset and age) and the service's `web::time_status` as a result, written straight from
  that value (`time_status_json`, a handler to route beside `web`'s text page by Accept).
  Units are in the member names (`offset_s`, `frequency_ppm`, `poll_log2_s`).

API: `vtr/web/json.hpp` (`body_parameter` and `body_writer` for described types,
`problem`, `response_sink`); the types' side is `json`'s `vtr/json/members.hpp`,
`vtr/json/fields.hpp` and `vtr/json/bind.hpp`. `vtr/web/testing/ask.hpp` (`ask`,
`answer`). `vtr/web/time_json.hpp` (`time_reading`, `reading`, `time_status_json`, and the
`time_status` result), its shapes in its header comment.

```cpp
#include <vtr/web/json.hpp>
struct item {
  std::optional<std::uint32_t> id;
  vtr::json::bounded<char, 32> name;
  static constexpr auto json = vtr::json::fields("id", &item::id, "name", &item::name);
};
web::result<item, web::not_found_t> find(store& db, std::uint32_t id);
web::result<web::created_with<item>, web::insufficient_storage_t> add(store& db, item posted);
using api = web::routes<web::get<"/items/{id}", find>, web::post<"/items", add>>;
```

Examples: `examples/web_json_first.cpp` (an API for a house's rooms, in
`examples/house.hpp`, served on Linux), `examples/web_json_check.cpp` (its tests, without
a network).

Standards: RFC 8259 (JSON, through `json`); RFC 9457 (problem details, the 400's and 422's
body);
RFC 6901 (JSON Pointer, its `pointer` member); RFC 9110 8.3 (Content-Type), 8.4
(Content-Encoding), 12.5.3 (Accept-Encoding), 15.3.2 (201)
and 15.5.14/15.5.16/15.5.21 (413, 415, 422), 15.6.4 (503).

Untrusted input: request bodies from any client; fuzzed by `web_json_fuzz`.
Footprint gate: `web-json_footprint`.
Compliance matrices (`research/protocols/compliance/`): `rfc9457.md`, `rfc8259.md`.

## Files

- `include/vtr/web/json.hpp`: `body_parameter` and `body_writer` for described types (the
  binding's templates), `problem`, `response_sink`, and `json_detail::response_writer`,
  the one writer type every result and the problem use.
- `include/vtr/web/testing/ask.hpp`: `ask`, a request to a router without a network.
- `include/vtr/web/time_json.hpp`: the NTP clock's reading and status as JSON.
- `include/vtr/web/detail/json_problem.hpp`: the body of a problem.
- `src/json.cpp`: the media type check, the 400 problem, the 413, 415 and 500.
- `src/named.cpp`: the 400 problem of a type with an enumeration, which has its names.
- `src/checked.cpp`: the 422 problem and the 503, which only a type with a `check()` or a
  container links.
- `src/time_json.cpp`: the reading, and the status written member by member.

## Ownership, cancellation, allocation

A parameter read from the body is the handler's for the call. Two pairs of member types
say what happens after it: a `std::string` and a `std::vector` own what they hold, in the
heap, and a handler that keeps them moves them. A `std::string_view` and a `std::span` are
for what is only looked at: they borrow the request's body, which the router pulled into
the request's arena (`web`'s README), or have their text and elements in that arena, so
they live as long as the request. A result is written into the response's buffers while
the handler's value is alive; nothing is kept after. Nothing suspends, nothing is
canceled, and nothing else allocates but, on a 400, the pointer's text in the arena; the
router rewinds the arena after any refusal.

### Errors

Every refusal of a body is a value, as a client sends them at line rate (decision 0096
item 4): 415, 413, 400 and 422 are answered before the handler is called, and counted in
the router's stats (`unsupported_media`, `bad_request`, and `refused` for the 413 and the
422). A heap that is full while a body's containers are filled is a 503, also `refused`:
`body_parameter::read` catches the `std::bad_alloc`, the one conversion boundary here, and
only for a type that can throw one, from its `check()` too. What else the type's own
functions throw, and any exception of a `check()` whose type has no container, goes on to
where a handler's exception goes. A result that cannot be written (no buffer
left, not finite, not UTF-8) is answered 500 with no body, not thrown: the handler has
returned by then.

## Limits and frames

- A body: the server's `max_body` (its own 413), the route's `web::json_limit<N>` when it
  has one (the router's 413, `web`'s README), and the request's arena, which holds the
  body and its decoded strings (the router's 413 when the body does not fit).
- Nesting: a described type's own depth plus `json::extra_depth` levels for unknown
  members, `too_deep` (400) past that.
- A result: the response's buffers, as many as the server's pool gives (500 when it
  refuses one).
- A body's containers: at most `json::most_memory<T>` of the body's limit, in the heap and
  the arena together ("Known hazards").
- Number conversions: only into the type's own members (a repeated member is refused
  before its value is read, an array past its bound before its element, and an unknown
  member is skipped unconverted). Without a list of any length that is a fixed count, so
  numbers built to be slow to read (`json`'s README, "Known hazards") cost a body no more
  than that, whatever its length; with a `std::vector` or `std::span` of `double`s without
  `json::at_most`, the body's limit is what bounds them.
- `ask`: an answer of at most 64 KiB, a 500 past that.
- No coroutines, no frames.

## Known hazards

- **A small body can fill much memory.** A list has an element for every few bytes of
  body, however large the element is. Measured with texts of 65,000 bytes: `[0,0,...]`
  takes 2 bytes of memory for each byte of body into a `std::vector<int>` and 4 into
  `double`s; `["","",...]` into strings of 32 bytes takes 10.7; `[{},{},...]` into structs
  of 1,012 bytes in which nothing is required takes 336, 21 MB for one body. Every request
  that is read at the same time takes that much. Give a route whose body has a list a
  `web::json_limit`, and hold `json::most_memory<T>` of it in a `static_assert` beside it;
  a member that is required, or `json::at_most` around the list, lowers it.
- A `std::string_view` or `std::span` member of a parameter dangles after the request, and
  nothing refuses to keep one: take a `std::string` or a `std::vector` for what stays.
- Only the body's own `check()` is asked. A body that has none does not compile when a
  member's type has one; a body that has its own must ask its members' itself, and nothing
  says so when it forgets one. A private or overloaded `check` that is not of the right
  form is not asked, and nothing says that either.
- A returned `std::span<const T>` is read after the handler has returned: it must point
  into the application's state or the request's arena, not into a local variable.
- A long result holds all of its buffers until it is sent, and all clients share the pool:
  a few that read slowly can make another's long result a 500 until `write_timeout`.
- A 500 for a result that cannot be written comes after the handler has run: what it
  changed stays changed.

## Not supported

- Content codings (gzip, br, ...) on a request body: 415, nothing is decoded.
- Content negotiation: a JSON result is JSON whatever Accept says, unless the route has an
  `accepts` predicate.
- A body that is a list itself (`[...]`): a compile error; give the list a name in a
  struct.
- `ask` of a route table with a coroutine handler or filter: a compile error.
- A body parameter on a coroutine handler by reference (a compile error: by value only),
  on GET, HEAD, DELETE or OPTIONS routes, or two on one handler (compile errors,
  `web_json_refused_*`).

## Verification

What each test covers is in [tests/README.md](tests/README.md).

- Results, bodies and every refusal at the router: `web_json_test`; a long result over
  HTTP/1.1 and HTTP/2: `web_json_serve_test`; the clock's reading and status as whole
  texts: `web_json_time_test`; what must not compile: `web_json_refused_*`.
- Bodies with containers and spans, a heap that is full, `check()`, lists as results, and
  `ask`: `web_json_containers_test`.
- Any body gives 201, 400, 413 or 422, and what is accepted reads back the same:
  `web_json_fuzz`.
- Over a network: `hello_web_twin`, `hello_web_linux`, `hello_web_qemu`; the guide's
  examples: `web_json_first_runs`, `web_json_check_runs`.
- A program without the adapter holds none of it: `hello_minimal_footprint_no_json`.
- Mutations: `tests/mutations.json`.

## Benchmarks

`web_json_bench`, 2026-12-16, Intel Core i7-4810MQ (2.8 GHz, 8 hardware threads, not
pinned), linux-clang (clang 20, optimized), under the measurement lock at a 1-minute load
of 0.92 to 1.06, `tools/bench/collect.py --runs 5 web_json_bench`, fastest median of five:

| Benchmark | ns/request |
|---|---|
| GET a described item, written as JSON | 347.2 |
| POST an item read from a JSON body, answered 201 | 868.2 |
