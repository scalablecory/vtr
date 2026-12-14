# Changelog: web

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- First version: the routing core (decision 0101). Route tables are types (routes,
  nested groups, controllers; function, member-function and captureless-lambda
  handlers), dispatched by node functions generated from a trie built by constant
  evaluation. Literals take precedence over captures, captures are typed by their
  handler's parameters, a trailing catch-all binds the rest of the path, and routes that
  differ only by `accepts` are negotiated per RFC 9110 12.5.1; every other overlap is a
  compile error naming both routes. Predicates on header, Content-Type, Accept, host and
  query, read in one pass. Bindings of state, the request's arena, the request and
  response, captures and query parameters, decoded once through `uri` into the arena;
  results as text, statuses and `result<T, Errors...>`. Refusals 400, 404, 405 with
  `Allow`, 406, 415 and 500 are values; HEAD runs GET routes. Tested per behaviour and
  per refused table, fuzzed by `web_match_fuzz`, benchmarked against a hand-written
  dispatcher by `web_bench`.
- Coroutine handlers (decision 0102): `handler_task<T>`, without the elision attribute,
  its frame from the request's arena (500 when it does not fit); a table with a
  coroutine route makes the router `http`'s awaited kind, returning an
  `awaited_response`. Captures and queries bind by value for them; `io::cancel_token`
  binds the connection's stop. Tests: `web_coro_test`, `web_serve_test`.
- `basic_fetcher` (`vtr/web/fetch.hpp`): a GET by name for a coroutine handler over
  `dns::connector` and a fresh `http::client`, its outcomes `fetch_status` values, the
  caller's stop closing the connection; web now depends on `dns`. `binds_state<Table, T>`
  says whether a table's handlers take a `T`. Integer captures convert without
  `<charconv>` (`detail::parse_integer`), so web builds freestanding. Tests:
  `web_fetch_test`, `web_bind_test`.
