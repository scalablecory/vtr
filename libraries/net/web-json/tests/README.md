# web-json's tests, one by one

The summary is in the component's [README](../README.md#verification).

- `web_json_test` (24 cases): results, an enumeration by its names, spans, a 100 KiB array
  past the response buffer, 201 with Location and without, a body by value and by
  `const&`, escapes and surrogate pairs, every 415 (content codings and quoted parameters
  included), 400 and 413 path with its problem body and pointer, a problem too large for
  the response buffer, the arena rewound, 507, 500 for a result with no buffer left (201
  included) or non-finite.
- `web_json_serve_test` (2 cases): a 100 KiB JSON array from one route table served whole
  over HTTP/1.1 and HTTP/2, from 4 KiB response buffers.
- `web_json_time_test` (6 cases): a reading of each quality and a status with every member
  and with none, the system synchronized as the clock is (from a step, not past the
  holdover, not on the RTC's time), compared as whole texts (names, units, order, absent
  members); a status too large for the response or holding a NaN is 500.
- `web_json_containers_test` (13 cases): a body's strings and lists kept after the
  request; `json::at_most`; each kind of list as a result, also one that can only be moved
  and makes its elements as it is read; a span's elements in the
  request's arena; a full heap answered with 503 and the next request served; `check()`'s
  422 with its pointer, a problem that is not UTF-8, and what `check()` throws; which
  types are read without a throw; an answer past the room that `ask` has, and the host,
  type and `Location` of an `ask`; an `ask` through a filter, which passes, refuses or
  throws.
- `web_json_refused_*`: a body on a GET route, two bodies on one handler, a `check()` that
  is not `const`, of another type, or of a member alone, and `ask` of a coroutine handler
  or filter do not compile.
- `web_json_fuzz`: any body through a router (201, a 400 problem that reads back, or 413)
  and through `json::read`, an accepted value rewritten and reread to the same text; and a
  body with containers, a span and a `check()` (200, 400 or 422).
- `web_json_first_runs`: the guide's server on io_uring, asked by a Python client; the
  talk is the one the guide shows, its refusals (400, 404, 413, 415, 422) included.
- `web_json_check_runs`: the guide's test, which asks the router without a network.
- `hello_web_twin` (`sim/twin_json.cpp`): `/items` over HTTP with each refusal and 507;
  (`sim/twin_test.cpp`) `/now` and `/ntp` as JSON against the clock's status;
  `hello_web_linux` and `hello_web_qemu`: POST with curl over HTTP/1.1 and HTTP/2.
- Pay-for-use: `hello_minimal_footprint_no_json` holds a program without the adapter to
  none of its names, and `hello_web_footprint_json` hello_web to them; the hooks `web`
  gained for it (`body_parameter`, `body_writer`, `body_answered`) cost such a program
  nothing (`footprint.py diff --symbols` of `hello_minimal` against main on kvm-x86_64).
- `mutations.json`: a change to the code for each behaviour, and the test that notices it.
