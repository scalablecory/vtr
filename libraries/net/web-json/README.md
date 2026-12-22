# web-json

Status: experimental (0.1.0). Decisions 0108 (items 1 to 7) and 0110.

Names: target `vtr::web-json`, include `<vtr/web/json.hpp>` (in `web`'s include
directory), namespace `vtr::web`.

JSON in and out of `web`'s handlers: a type described for `json` (`json::fields`) becomes
a handler result answered as `application/json` and a handler parameter read from the
request body. It is an adapter of its own so that `web` never depends on `json`: a program
that does not include its header links no JSON code. It adds no routing, negotiation or
schema: Accept is not consulted, and what a body may hold is its type's description.

- A described `T` or `std::span<const T>` returned, alone or in `web::result` or
  `web::created`: 200 (or 201) `application/json`, written into the response buffer, and
  on into further buffers past it, with no intermediate document.
- A described `T` parameter (by value or `const T&`, one per handler, on POST, PUT or
  PATCH): read with `json::read`, its escaped strings decoded into the request's arena.
- 415 for a Content-Type that is absent, not `application/json` or `*/*+json`, or with a
  charset other than UTF-8, and for a Content-Encoding other than `identity` (with
  `Accept-Encoding: identity`); 413 when the arena cannot hold the decoded strings; 400
  as an RFC 9457 `application/problem+json` body naming the first bad member by its RFC
  6901 JSON Pointer.
- A result with no buffer left for it (out of memory), or that holds a NaN, an infinity or
  a string that is not UTF-8, is 500 with no body.
- `web`'s NTP clock as JSON (decision 0108 amendment A2): a reading (`web::reading`, a
  described `time_reading`: the RFC 3339 time, its quality, and from NTP the stratum,
  offset and age) and the service's `web::time_status` as a result, written straight from
  that value (`time_status_json`, a handler to route beside `web`'s text page by Accept).
  Units are in the member names (`offset_s`, `frequency_ppm`, `poll_log2_s`).

API: `vtr/web/json.hpp` (`body_parameter` and `body_writer` for described types,
`response_sink`); the types' side is `json`'s `vtr/json/fields.hpp` and `vtr/json/bind.hpp`.
`vtr/web/time_json.hpp` (`time_reading`, `reading`, `time_status_json`, and the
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

Example: `examples/web_json_example.cpp` (an item answered, one posted and answered 201,
a bad body answered as a problem).

Standards: RFC 8259 (JSON, through `json`); RFC 9457 (problem details, the 400 body);
RFC 6901 (JSON Pointer, its `pointer` member); RFC 9110 8.3 (Content-Type), 8.4
(Content-Encoding), 12.5.3 (Accept-Encoding), 15.3.2 (201)
and 15.5.14/15.5.16 (413, 415).

Untrusted input: request bodies from any client; fuzzed by `web_json_fuzz`.
Footprint gate: `web-json_footprint`.
Compliance matrices (`research/protocols/compliance/`): `rfc9457.md`, `rfc8259.md`.

## Files

- `include/vtr/web/json.hpp`: `body_parameter` and `body_writer` for described types (the
  binding's templates), `response_sink`, and `json_detail::response_writer`, the one
  writer type every result and the problem use.
- `include/vtr/web/time_json.hpp`: the NTP clock's reading and status as JSON.
- `src/json.cpp`: the media type check, the 400 problem and the 500.
- `src/time_json.cpp`: the reading, and the status written member by member.

## Ownership, cancellation, allocation

A parameter read from the body is the handler's for the call: its `std::string_view`
members borrow the request's body, which the router pulled into the request's arena
(`web`'s README), or are decoded into that arena, so they live as long as the request; a handler that keeps one copies it (into a
`json::bounded<char, N>`, which holds its own text). A result is written into the
response's buffers while the handler's value is alive; nothing is kept after. Nothing
suspends, nothing is canceled, and nothing allocates but the decoded strings and, on a
400, the pointer's text in the arena; the router rewinds the arena after any refusal.

### Errors

Nothing here throws. Every refusal is a value, as a client sends them at line rate
(decision 0096 item 4): 415, 413 and 400 are answered before the handler is called, and
counted in the router's stats (`unsupported_media`, `refused`, `bad_request`). A result
that cannot be written (no buffer left, not finite, not UTF-8) is answered 500
with no body, not thrown: the handler has returned by then.

## Limits and frames

- A body: the server's `max_body` (its own 413), the route's `web::json_limit<N>` when it
  has one (the router's 413, `web`'s README), and the request's arena, which holds the
  body and its decoded strings (the router's 413 when the body does not fit).
- Nesting: a described type's own depth plus `json::extra_depth` levels for unknown
  members, `too_deep` (400) past that.
- A result: the response's buffers, as many as the server's pool gives (500 when it
  refuses one).
- Number conversions: only into the type's own members, a fixed count (a repeated member
  is refused before its value is read, an array past its bound before its element, and an
  unknown member is skipped unconverted), so `json`'s slow doubles near the ends of the
  range cost a body at most that many conversions, whatever its length.
- No coroutines, no frames.

## Known hazards

- A `std::string_view` member of a parameter dangles after the request: copy it to keep it.

## Not supported

- Content codings (gzip, br, ...) on a request body: 415, nothing is decoded.
- Content negotiation: a JSON result is JSON whatever Accept says, unless the route has an
  `accepts` predicate.
- A body parameter on a coroutine handler by reference (a compile error: by value only),
  on GET, HEAD, DELETE or OPTIONS routes, or two on one handler (compile errors,
  `web_json_refused_*`).

## Verification

- `web_json_test` (23 cases): results, spans, a 100 KiB array past the response buffer,
  201 with Location and without, a body by value and by `const&`, escapes and surrogate
  pairs, every 415 (content codings and quoted parameters included), 400 and 413 path with
  its problem body and pointer, a problem too large for the response buffer, the arena
  rewound, 507, 500 for a result with no buffer left (201 included) or non-finite.
- `web_json_serve_test` (2 cases): a 100 KiB JSON array from one route table served whole
  over HTTP/1.1 and HTTP/2, from 4 KiB response buffers.
- `web_json_time_test` (6 cases): a reading of each quality and a status with every member
  and with none, the system synchronized as the clock is (from a step, not past the
  holdover, not on the RTC's time), compared as whole texts (names, units, order, absent
  members); a status too large for the response or holding a NaN is 500.
- `web_json_refused_*`: a body on a GET route and two bodies on one handler do not compile.
- `web_json_fuzz`: any body through a router (201, a 400 problem that reads back, or 413)
  and through `json::read`, an accepted value rewritten and reread to the same text.
- `hello_web_twin` (`sim/twin_json.cpp`): `/items` over HTTP with each refusal and 507;
  (`sim/twin_test.cpp`) `/now` and `/ntp` as JSON against the clock's status;
  `hello_web_linux` and `hello_web_qemu`: POST with curl over HTTP/1.1 and HTTP/2.
- Pay-for-use: `hello_minimal_footprint_no_json` holds a program without the adapter to
  none of its names, and `hello_web_footprint_json` hello_web to them; the hooks `web`
  gained for it (`body_parameter`, `body_writer`, `body_answered`) cost such a program
  nothing (`footprint.py diff --symbols` of `hello_minimal` against main on kvm-x86_64).
- Mutations: `tests/mutations.json`.

## Benchmarks

`web_json_bench`, 2026-12-16, Intel Core i7-4810MQ (2.8 GHz, 8 hardware threads, not
pinned), linux-clang (clang 20, optimized), under the measurement lock at a 1-minute load
of 0.92 to 1.06, `tools/bench/collect.py --runs 5 web_json_bench`, fastest median of five:

| Benchmark | ns/request |
|---|---|
| GET a described item, written as JSON | 347.2 |
| POST an item read from a JSON body, answered 201 | 868.2 |
