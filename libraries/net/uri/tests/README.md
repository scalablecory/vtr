# uri's tests, one by one

The summary is in the component's [README](../README.md#verification).

- `uri_test`: the grammar's classes at their edges and refusals, every host kind and IPv6
  alternative, the request-target forms (CONNECT's and http's empty hosts and ports
  refused, every form recomposed), `split_absolute_target` against `parse_target` on what
  both take and refuse, IP literals included, decoding (borrowed, exact allocation,
  invalid escape, no room, in place, `escapes::unreserved`), segments and query
  parameters.
- `uri_resolve_test`: every example of RFC 3986 5.4.1 (23) and 5.4.2 (19), the 53 other
  entries of Go's `net/url` `resolveReferenceTests` (all pass, no deviation), 5.2.4's
  dot-segment examples, 6.2.2's normalization example and 6.2.3's http rules.
- `uri_origin_test` (7 cases): every link of `tests/browser/links.inc` resolved against a
  home, kept or refused as the table says, and never kept where the browser leaves the
  site; hosts, ports and schemes that make one origin and those that do not; a full arena
  is not "no".
- `uri_redirect_test` (9 cases): a Location that is a path, a query, empty or a whole
  address; another host, port or scheme; https to http, `file:` and `javascript:`, a host
  or port that is none; names and passwords, fragments, escapes; a full arena at each of
  the two pieces.
- `uri_browser_test`: the same table given to `new URL()` in a browser without a window;
  skipped where there is none (Microsoft Edge 159 agreed with every row on 2026-12-25).
- `uri_text_test` (15 cases): encoding for a path, a query and a form; `with_query` and
  `with_path` with names that hold delimiters, are there already or cannot be in a path; a
  `site` made of every kind of misspelled address, and the links that stay on a good one;
  `with_host` with addresses and hosts that are none; `without_fragment`;
  the string calls against the arena's; the place of each kind of mistake, and what
  `explain` says, with a name and password never in it.
- `uri_fuzz`: properties over every entry point, `query_params`, `find` and `port_number`
  included: recomposition of a reference and of each target form is the input; an http
  target has a host; `split_absolute_target` takes exactly what `parse_target` takes;
  `is_ipv6` agrees with a second implementation of the grammar written side by side of
  the "::"; both `decodes_to` modes agree with `decode`; the parameters rebuild the query;
  normalize is idempotent and its result parses; a resolution parses; no dot segment
  survives; every allocation is a heap run of exactly its size, so a write past it is out
  of bounds, and normalize's and resolve's results stay within their documented bounds.
  Seeds reach every target form, 5.2.4's rootless rules, malformed IP literals and an
  out-of-range port.
- `uri_first_runs`, `uri_links_runs`, `uri_login_runs`, `uri_files_runs`: the guide's
  programs print what the guide shows; the last two are given hostile addresses.
- `mutations.json`: a change to the code for each behaviour, and the test that notices it.
