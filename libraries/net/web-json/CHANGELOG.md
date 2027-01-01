# Changelog: web-json

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- Changed (decision 0295): memory that is not there has no answer. The 503 for a full heap
  and the 413 for a request's arena that could not hold a body's texts are gone, and a
  400's problem always has its `pointer`. Bound each route's body with `web::json_limit`.
  The usage guide says so.
- The 400 and 422 of a body are written by an object with `answer_refusal`
  (`web/refusals.hpp`) when the program has one. The usage guide says so.
- Fixed: `web::testing::ask` of a table with a `web::filter` answered an empty 200 for each
  route behind it, whatever the filter and the handler said, so a test could pass that
  should not have. It runs them now and gives their answer: look again at a test that
  expected a 200 there. `ask_options::authorization` sends the field that a filter looks
  at.
  Usage guide unchanged: `web`'s guide shows it, beside the filter that it tests.
- A result may be any list of described elements that can be gone through, also one that
  makes each element then, and a type that can only be moved. The usage guide says so.
- The guide's outputs follow `web`'s standard reason phrases: a body past the router's
  limit says `413 Content Too Large`, and `web::insufficient_storage()` says `507
  Insufficient Storage`.
- An enumeration with names (`json::names`) in a body and in a result. A 400 for a text that
  is none of them has them in its problem, as the extension member `names`.
- A body may have `std::string`, `std::vector`, `std::map` and `std::span<const T>`
  members, and `json::members` (decision 0255). A full heap is a 503. A type's
  `std::optional<web::problem> check() const` is asked before the handler; what it finds
  is a 422. `std::vector<T>`, `json::bounded<T, N>` and `std::array<T, N>` are results.
  `web::testing::ask`, in `vtr/web/testing/ask.hpp`, asks a router without a network. A
  problem whose text is not UTF-8 is its status alone. A type without containers and
  without a `check()` is read and answered as it was. The usage guide shows all of it.
  Known hazards (README): "A small body can fill much memory", "A `std::string_view` or
  `std::span` member of a parameter dangles after the request", "Only the body's own
  `check()` is asked". A type with a `check` of another form, or a member's alone, is no
  body: it does not compile.
- A usage guide, `USAGE.md`, with a server and its tests, `web_json_first` and
  `web_json_check`, in place of `web_json_example`. Known hazards (README): "A returned
  `std::span<const T>` is read after the handler has returned", "A long result holds all
  of its buffers until it is sent", "A 500 for a result that cannot be written comes after
  the handler has run".
- A result longer than the response buffer goes on into further buffers (http's
  `response::write`, decision 0124 item 1): 500 only when none is left.
- Its tests, fuzz target, benchmark and example hand the router requests over an
  `alloc::arena` (decision 0114).
- The status's `system` says `synchronized`, `stratum` and `leap` as the text page does,
  the clock's view (`web::clock_system`): synchronized from the first step, before the
  discipline's first update too (decision 0108 amendment A5).
- Experimental (decisions 0108 items 1 to 7, 0110): `<vtr/web/json.hpp>` makes a
  JSON-described type a handler result (200 `application/json`, written into the
  response buffer; spans as arrays; inside `web::result` and `web::created`) and a handler
  parameter read from the body (415 for another media type or charset, 413 for an arena
  too small for its strings, 400 as an RFC 9457 problem with the RFC 6901 pointer of the
  first bad member).
- A request body with a Content-Encoding other than `identity` is 415 with
  `Accept-Encoding: identity` (RFC 9110 15.5.16); it was read as JSON. The media type
  check skips a `;` inside a quoted parameter value and unquotes a quoted charset (RFC
  9110 5.6.4); it split the value there.
- The body parameter specializes `web::body_parameter` (web's trait, renamed from
  `web::body_reader`); the router has pulled the body into the request's arena before it
  reads, so a body is not bounded by a connection buffer, only by `limits.max_body`.
- `<vtr/web/time_json.hpp>`: `web`'s NTP clock as JSON, a reading (`web::reading`,
  `time_reading`) and `web::time_status` as a result (`time_status_json`).
- Every result and the 400 problem share one writer type (`json_detail::response_writer`,
  64 levels), so a program instantiates the writer once whatever its results' depths.
