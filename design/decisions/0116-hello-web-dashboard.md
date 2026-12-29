# 0116: hello-web's dashboard: the page, its routes, and what each opts into

- Status: auto-accepted (items 1 to 7 implemented 2026-12-17); amendment A1 (item 8)
  auto-accepted (implemented 2026-12-17); amendment A2 (item 9) auto-accepted (implemented
  2026-12-18); amendments A3 to A6 proposed (2026-12-22)
- Date: 2026-12-17
- Phase: 12g
- Governs: `examples/hello-web/`, `libraries/net/web/`, `platforms/web-host/`,
  `libraries/net/http3/`, `showcases/hello-web.md`, `tests/hello-minimal/`,
  `examples/collector/`

## Context

Plan 12g part (i) (the owner, 2026-12-17): `/` serves a static page whose script reads the
showcase's own JSON routes, so hello-web shows a website built on the libraries, not only
REST routes. Decision 0108 settled hello-web's parts (a) to (f); this record adds the
dashboard on top of them. Constraints from the tree:

- Strict pay-for-use: each new route or source is an argument to `web::run` (a host
  option or a state object), so `hello_web`'s footprint gates price each, and a program
  that does not pass it links none of it.
- A handler's body is written into the response buffer (`http::response::write`), 4,096
  bytes on the UEFI host (`uefi_host::resp_buffer_bytes`) less the head's room
  (`http::response::header_room`, 512); a larger body is a 500. 12d's static files on
  `fat` are not needed for one page.
- `/` answers "Hello from vtr!" today, and some 40 tests and examples read it.
- `libraries/time/stability/` computes ADEV, MDEV and TDEV exactly over a uniformly
  spaced phase series (`stability::history`, `streaming.hpp`); the NTP service hears each
  of the discipline's updates (`ntp_service::adjusted`), including startup bursts and
  updates from different surviving sources between system poll intervals.

## Alternatives

- **The page's asset.** (a) A raw string literal in a header written by hand: no build
  step, but the page is edited inside C++ quoting. (b) `#embed`: GCC 14 lacks it. (c) A
  header generated at configure time from examples/hello-web/dashboard.html (CMake's
  `file(READ)` into a raw string, the file a configure dependency): the page stays a plain
  HTML file a browser opens; chosen.
- **Serving it at `/`.** (a) Replace the greeting: every test of `/` changes, and a
  client with no Accept gets HTML. (b) Negotiate, as `/ntp` does (`web::accepts`): the
  greeting for `text/plain` first, the page for `text/html`. A browser rates `text/html`
  above `*/*`, so it gets the page; curl and the tests, which send `*/*` or no Accept,
  keep the greeting. Chosen.
- **Where the stability record lives.** (a) A state object the application passes and the
  host connects to the NTP service at start, as `connect_identity` does: the service then
  needs a pointer and a test on every update in every image with `web::ntp`, opted in or
  not. (b) A host option, `web::stability{}`, which makes the NTP service's type carry the
  record (a template parameter, empty otherwise), and the handler reaches it through the
  wall clock's service hooks, as `/ntp`'s status does. Without the option the service has
  no field, no call and no code; the hooks table, one per image with `web::ntp`, has one
  more null entry. Chosen: the one entry is 8 bytes of read-only data, the only cost
  outside the opt-in (item 6).
- **Sampling.** Stability estimators need samples spaced uniformly. (a) A timer that
  samples the last offset every fixed interval repeats one measurement between polls and
  makes the short taus meaningless. (b) Retain one actual discipline update (a slew) per
  nominal poll interval, with monotonic arrival times within 1% of that interval. Early
  burst and concurrent source updates are ignored; missing intervals, backwards time,
  steps and poll changes restart the series. Chosen: every retained sample is a real
  measurement, with bounded cadence tolerance and no interpolation. Counting every slew
  as a full poll interval was incorrect because bursts and multiple sources update the
  discipline more frequently (corrected 2026-12-18).

## Decision

- **1. The page.** examples/hello-web/dashboard.html is one HTML file with its style and
  script inline, no external resource. CMake generates `<hello_web/dashboard.hpp>` from it
  at configure time (`hello_web::dashboard`, a `std::string_view`), on the include path of
  every hello-web build (the Linux process, the images, `hello_web_sim`); editing the file
  reconfigures. The build refuses a page over 3,584 bytes (a `static_assert` in the
  generated header) (the UEFI response buffer less the head's room), so it always fits one
  buffered response on every host and HTTP version.
- **2. `web::html`.** `<vtr/web/html.hpp>` (in `web`): a handler result holding a
  `std::string_view` of static text, written as 200 with `Content-Type: text/html;
  charset=utf-8` (a `body_writer`). A program that does not include it has none of it.
- **3. The index route.** hello.cpp routes `/` twice: `web::get<"/", hello,
  web::accepts<"text/plain">>` then `web::get<"/", dashboard,
  web::accepts<"text/html">>`; `dashboard()` returns `web::html{hello_web::dashboard}`.
  Every other route is unchanged.
- **4. The script.** Plain JavaScript in the page: every 5 s it fetches `/ntp` and
  `/stability` with `Accept: application/json` (and later parts' routes, items 8 and 9),
  and redraws its panels in place: the clock (time, quality, stratum, offset), the
  system's NTP state, a row per source, and a log-log chart of ADEV, MDEV and TDEV
  against tau drawn as inline SVG. A route that fails leaves its panel marked stale; the
  page never reloads.
- **5. `/stability` and its JSON.** `web::stability_json(web::wall_clock&)`, a handler in
  `<vtr/web/stability.hpp>` (web-host's common headers), answers:

  ```json
  {"tau0_s":64,"samples":37,"series":2,
   "points":[{"tau_s":64,"adev":1.2e-9,"mdev":1.1e-9,"tdev_s":4.5e-8,"terms":35}, ...]}
  ```

  `tau0_s` is the current series' sample interval (the system poll interval, seconds),
  `samples` its sample count, `series` how many series have started (a step or a poll
  change starts one). `points` has one row per averaging factor m = 1, 2, 4, ..., 128 (tau
  = m tau0) with ADEV and MDEV (dimensionless) and TDEV (seconds), each absent until it
  has a term; `terms` is ADEV's term count. Before the first sample `tau0_s` is absent and
  `points` empty (`{"samples":0,"series":0,"points":[]}`). Without `web::stability` the
  handler answers 404 (a table that routes it without the option still compiles and serves
  the rest).
- **6. `web::stability{}`, the opt-in.** A host option (`web::host_option`, needs
  nothing of the host) in `<vtr/web/stability.hpp>`, valid only beside `web::ntp`. With it
  each host's NTP part builds `ntp_service` with `web_host::clock_stability` as its
  `Stability` parameter (`<vtr/web_host/clock_stability.hpp>`): a 512-entry
  `stability::history<1>` (phase in nanoseconds) and the `adev`, `mdev` and `tdev`
  estimators over 8 octave factors, about 13 KB in the service. Retained slews push the
  discipline's combined offset (`engine.system_offset()`, rounded to whole nanoseconds),
  gated by the monotonic executor time and the cadence rule above. Estimators use nominal
  tau0, so arrival jitter within the stated tolerance is an approximation. A step, poll
  change, missing interval or backwards time clears the history and sums and starts a
  series. Without the option the parameter is an empty type: no
  field, no call. `web::wall_clock::service_hooks` gains a `stability` entry, null
  without the option, which `wall_clock::stability(out)` calls. (Replaced by amendment
  A1: the hook is on `web::host_view`, and `stability_json` takes the view.)
- **7. The footprint gates.** `hello_web_footprint_stability` requires
  `clock_stability_record` and the service's `stability_of` in `hello_web`;
  `hello_minimal_footprint_no_ntp` (no `web::ntp`) forbids `clock_stability`.
- **8. The metrics route (later step).** `web::metrics{}`, a host option, routes the
  host's counters and gauges as one JSON document at `/metrics`: requests by version and
  status, TLS handshakes and failures, connections open and refused, the TCP and IP
  counters, DHCP and mDNS events, uptime, and the memory gauges (the page heap, each
  pool's pages and leases, the request arenas), the pools gauge `hello_web_report` prints
  today among them. Its shape is settled when it is built, in an amendment here.
- **9. The live log (later step).** `/log`, server-sent events through a `log::sink` that
  fans records out to the open streams, each with a bounded queue that drops its oldest
  records and says so; it waits on 12d's server-sent events item.

## Amendments

- **A1. `/metrics`, the host view, and how the page grows (item 8 settled, 2026-12-17).**
  Amended by decision 0284: the metrics hook, `server_metrics` and its `fill_*` functions
  are replaced by state objects and host parts reporting `metrics_name` and `metrics()`;
  see A7.
  - *The host view.* `web::host_view` (`<vtr/web/host_view.hpp>`, web-host's common
    headers) is what a handler takes by reference to read what the host keeps: two hooks,
    each a function and its context, `stability(out)` and `metrics(out)`, false with `out`
    unchanged when the host set none. The application holds one and binds it into the
    router after its state objects and the clock (before the fetcher) only when the host
    options have `web::stability` or `web::metrics` (`web_host::view_for<Options...>`; no
    view otherwise, as `no_clock`). The host sets the hooks once the set is built: the NTP
    service's record for `web::stability`, the host's counters for `web::metrics`.
  - *Stability moves onto it.* `wall_clock::service_hooks::stability` and
    `wall_clock::stability` are removed; `web::stability_json` takes `web::host_view&`. An
    image with neither option binds no view and has no hooks entry: item 6's 8 bytes of
    read-only data are gone. An image with one option carries the other's empty hook (two
    null pointers in the application), a cost inside an opt-in.
  - *The option and the route.* `web::metrics{}` (`<vtr/web/metrics.hpp>`, a host option
    that needs nothing of the stack) and `web::metrics_json(web::host_view&)`, 404 without
    the option. The document, each object present when the host has its source:

    ```json
    {"uptime_s":812.5,
     "http":{"connections":31,"active":1,"refused":0,"requests":96,"bad_requests":0,
             "timeouts":0,"handler_failures":2,"no_buffer":0,"arena_refusals":0},
     "routes":{"not_found":3,"method_not_allowed":0,"not_acceptable":1,"bad_request":0,
               "refused":0,"failures":2},
     "tls":{"handshakes":12,"failures":1,"slot_refusals":0},
     "ip":{"rx_frames":900,"tx_frames":880,"rx_dropped":0,"tx_dropped":0,"bad_ip":0,
           "fragments_dropped":0,"icmp_echo":2},
     "tcp":{"segments_in":700,"segments_out":690,"retransmissions":1,"resets_sent":0,
            "closed":30,"timed_out":0,"reset_by_peer":0,"syn_dropped":0}}
    ```

    `uptime_s` is the host's executor time since the server started; `http` is
    `http::server_stats` (over HTTPS too, which the plain server's counters share);
    `routes` the router's refusals (`web::router_stats`); `tls` the HTTPS part's
    (`web_host::https_stats`, with `web::https`); `ip` and `tcp` the native stack's
    (`net::stack_stats`, on the UEFI host and the twin; the Linux host's kernel stack has
    none to give); `dhcp` the DHCPv4 client's (`dhcp::client_stats`, on the UEFI host, the
    only one that runs one) and `mdns` the responder's (`mdns::responder_stats`, with
    `web::mdns`), filled by `fill_dhcp` and `fill_mdns`; `requests` the handler's answers
    by HTTP version and status class (below). The memory gauges (the page heap, each
    pool's pages and leases, the request arenas, today `hello_web_report`'s) are a later
    object of the same document, added with its source, so a client reads the objects it
    knows and ignores the rest.
  - *Requests by version and status.* `"requests":{"http1":{"1xx":0,"2xx":80,"3xx":0,
    "4xx":4,"5xx":2},"http2":{...}}`, after `routes`. A count in `http` and `http2` would
    add fields and code to every server, with or without the option, so the count is a
    `web_host::request_counter<Events>` (`<vtr/web_host/request_counts.hpp>`): a
    `request_events` that counts each report of `logged_handler` by the head's
    `version_major` (2 from `http2`) and the status's class, a handler's throw as 5xx,
    then passes the report on to the event log's events (none without `web::event_log`).
    A host with `web::metrics` serves its handler through `logged_handler` over the
    counter; without it the counter is an empty `no_request_counter` and the served
    handler is what it was. Not counted: the answers the server makes itself (a parse
    refusal, a connection refused at the limit), which `http`'s `bad_requests` and
    `refused` count.
  - *The fill.* Each host's set (the twin's bundle, the UEFI `option_services`, the Linux
    run's `linux_host::metrics_source`) keeps the start time only with `web::metrics`
    and sets the view's metrics hook to its own `metrics_of`, which reads its counters
    where they live through `<vtr/web_host/metrics_fill.hpp>`'s `fill_http`, `fill_tls`
    and `fill_stack`. Without the option no start time, no hook, no code.
  - *How the page grows.* The page stays one buffered response; each further panel's
    script is a separate embedded asset (examples/hello-web/metrics.js, at most 3,584
    bytes, `<hello_web/metrics_js.hpp>`) served at its own route as `web::script`
    (`<vtr/web/script.hpp>` in `web`: 200 with `text/javascript; charset=utf-8`, as
    `web::html`). The page loads it with `<script src="/metrics.js">`; its panel polls
    `/metrics` every 5 s and is marked stale when the route fails (404 included). A
    forwarded body (`http::response::forward`) was the alternative: it needs a retained
    buffer per page on every host for one page, and still one cap per response.
  - *The footprint gate.* `hello_web_footprint_metrics` requires the hook (`metrics_of`)
    and the document's writer (`server_metrics`) and the counter (`request_counter`) in
    `hello_web`; `hello_minimal_footprint_no_ntp` (no option) forbids the three and
    `host_view`.

- **A2. The live log (item 9 settled, 2026-12-18).**
  - *The option and the route.* `web::live_log{.records = 64}` (`<vtr/web/live_log.hpp>`,
    a host option that needs nothing of the stack and needs `web::event_log`) and
    `web::log_stream`, the handler of an events route (decision 0117):
    `web::events<"/log", web::log_stream>`. The route takes the host view, which the
    option adds to `view_for`'s list; the view gains a pointer, `live_log()`, null without
    the option (the stream then ends at once).
  - *One ring, a position per stream.* The event-log part owns a `web::log_feed`: a ring of
    `records` lines of at most 320 bytes, formatted once, from the heap. Its sink
    (`web_host::log_feed_sink`, after the host's other sinks) prints each record into the
    ring as `log::console_sink` prints it with colours, and takes the host's UTC offsets
    as the console does. Each stream keeps only its position: a per-stream queue of
    copies would cost a copy per stream per line for the same bound. The bound per stream
    is the ring: a stream more than `records` lines behind skips to the oldest line held
    and first sends one event `dropped` whose data is how many it skipped.
  - *The logger never waits.* The sink writes over the oldest line and wakes the waiting
    streams through `sync::wait_list` (posted to the executor, never resumed inside the
    drain). A stream copies the lines it sends out of the ring, so the ring may move on
    while the send waits.
  - *The event.* One event per record, named for the level (`debug` to `error`), its data
    the console's line with its ANSI SGR sequences (the time, the level's letter, the
    category, the message); a page renders or strips them.
  - *Bursts.* A stream sends up to four lines (and the `dropped` event) with one flush,
    through `event_writer::send(span)`, which decision 0117 gains here: a flush per line
    held a response buffer per line until the peer acknowledged it, and a burst took the
    twin's eight.
  - *The slot.* A stream holds a waiter while it waits and its batch's copies in its frame;
    the client's going (the writer's stop) ends the wait and the stream, and both go back.
  - *The wrapper.* `web_host::logged_handler` forwards `streams()` and `stream()` when its
    handler is mixed, and reports a streamed request when its stream ends (no peer).
  - *The footprint gate.* `hello_web_footprint_live_log` requires `log_feed` in
    `hello_web`; `hello_minimal_footprint_no_ntp` forbids it.

- **A3. The memory gauges in `/metrics` (item 8's last object, 2026-12-22).**
  - *The object.* `"memory"`, last in the document, on every host with `web::metrics`:

    ```json
    "memory":{"page_heap":{"page_bytes":4096,"taken":1023,"held":700,"free":322},
              "default_pool":{"chunks":3,"given_back":1},
              "pools":[{"name":"conn","buffer_bytes":16384,"buffers":4,"leased":1,
                        "bytes":65536,"failures":0}, ...],"pools_unlisted":0,
              "arenas":{"page_bytes":4096,"pages":1,"runs":0,"spare":true,"refusals":0,
                        "peak_used":1800,"peak_held":4096}}
    ```

    `page_heap` is the system page heap's chunk gauge (`alloc::system_pages_gauge`),
    absent where the build's pages come from `::operator new` (the sanitizers): an
    unavailable gauge is left out, never shown as zero. `default_pool` is the executor
    core's arena chunks (every coroutine frame's). `pools` lists each of the host's buffer
    pools: its buffers' size, the buffers held and leased now, the bytes they take (the
    strides) and the acquires refused. `arenas` is the request arenas' memory
    (`web_host::arena_pages`): the pages and runs live arenas hold, the spare, the refused
    takes and the peaks.
  - *The list is the option's.* `web_host::pool_registry`
    (`<vtr/web_host/memory_gauges.hpp>`, included by `<vtr/web/metrics.hpp>` only) is a
    member of each host's set only with `web::metrics`; the set lists its pools once its
    parts are built: the host's own (the connection and response pools; on UEFI the
    receive, transmit, reassembly and DHCP pools and the stack's connection buffers; the
    fetcher's when the table fetches) and each part's through the part's
    `list_pools(registry)` (NTP's resolver and client, mDNS, DHCPv6; on Linux the mDNS
    part's rtnetlink pool too). A pool never enters a list at construction, so a program
    without the option has no list, no call and no field. The registry's entries take a
    page from the heap and double past it (no compile-time count, decision 0124); a join
    the heap refuses is counted in `pools_unlisted`. The twin's stack pools are the test's
    and not listed.
  - *What it replaces.* The UEFI-only memory report (`memory_report.hpp`'s fixed list of
    32 under `VTR_WEB_HOST_MEMORY_REPORT`, printed on a connection to port 11 by the
    `hello_web_report` image) is removed: `/metrics` gives the same gauges on every host.
  - *The footprint gate.* `hello_web_footprint_metrics` requires `pool_registry`;
    `hello_minimal_footprint_no_ntp` forbids it.

- **A4. The live log's error event is `err` (amends A2's event names, 2026-12-22).** An
  event named `error` is also delivered to an `EventSource`'s `onerror`, so a client that
  marks its stream down on `onerror` misread every error line. The level's events are
  `debug`, `info`, `notice`, `warning` and `err`, the priority keywords of syslog's
  configuration (`LOG_ERR`'s is `err`); the page's script listens for `err` and treats
  every `onerror` as the stream's own.

- **A5. The answers the server makes itself, by version (amends A1's requests,
  2026-12-22).** Each version's row of `requests` gains `bad_requests`, the requests the
  server refused itself before routing them: over HTTP/1.1 a parse refusal
  (`http::server_stats::bad_requests`, every connection without an HTTP/2 preface), over
  HTTP/2 a field list over the limits answered 431 and a stream reset for the peer's
  stream error (`http2::server_stats::too_large` and `http2::stats::stream_errors`, with
  `web::h2`; 0 without). A connection refused at the connection limit is turned away
  before any byte of a request is read, so its version is unknown: a row
  `"unknown":{"refused":N}` (`rejected_connections`) says so rather than guessing. A
  connection whose task's frame the heap refused (`frame_refusals`) is a refusal of
  memory, not of a request, and stays out of `requests`.

- **A6. HTTP/3 in `/metrics` and in the boot report (amends A1 and A5, 2026-12-22).**
  `requests` gains an `http3` row beside `http2`'s: the answers to requests whose head
  has `version_major` 3 (before, they were counted in `http2`), and as its
  `bad_requests` the requests its connections answered without the handler (413, 431,
  503) or reset for a stream error (`http3::server_stats::protocol_answers`, added from
  each connection's `http3::stats` after its turns). The row is present on every host, 0
  without `web::h3`, as `http2`'s is without `web::h2`. With `web::h3`, a top-level `h3`
  object holds the service's own counters: `connections` and `refused_connections`
  (QUIC connections served, and closed for want of their state), `refused_requests`
  (no record for a request), `slot_refusals` (serve runs whose slots the heap refused:
  HTTP/3 neither served nor announced) and `no_datagram_buffer` (datagrams dropped or
  not sent for want of a buffer, decision 0124). The dashboard's panel renders every
  object of the document, so it shows both with no change to its code. The UEFI boot
  report's worst case gains `HTTP/3 N KiB`: `web::h3::connections` slots of
  `h3_service::slot_bytes` each. HTTP/3's datagram buffers and request streams are not
  counted, as no limit of the report bounds them.

- **A7. Metrics through the set's parts and state objects (decision 0284).** Decision
  0284 item 3 replaces A1's closed metrics list: a state object given to `run` and a host
  part each report their own object in `/metrics` through an optional `metrics_name` and
  `metrics()` found by shape, from a described type; the set builds the document from
  them beside the host counters, so an application adds its own objects, and the host's
  own parts report the stack and pool gauges the same way. `server_metrics` and its
  `fill_*` functions go, and the metrics hook of `web::host_view` is no longer how a
  part reports; `web::metrics{}` stays the option that serves `/metrics` and its host
  counters, and `web::metrics_json` stays in `web`. The application's own routes do not
  add `/metrics`; the framework serves it from the option and the set. The collector's
  `readings` and `sweeper` are the first such objects (`examples/collector/README.md`).

## Consequences

- Browsers get the dashboard at `/`; every client that asked for the greeting still gets
  it, so no existing test changes.
- The page is capped at 3,584 bytes: its script stays small and hand-written. A larger
  page needs a forwarded body (a retained buffer, `http::response::forward`) or 12d's
  static files; revisit then.
- An image with `web::ntp` and without `web::stability` carries 8 more bytes of
  read-only data (the hooks entry).
- The stability chart restarts after a step or a poll change; at the usual poll of
  1,024 s the longest tau (m = 128) needs a day and a half of slews.

## Evidence

- `uefi_host::resp_buffer_bytes` and `http::response::header_room`, read 2026-12-17.
- `stability::estimator::span()`: MDEV and TDEV need 3m + 1 entries; m = 128 needs 385,
  so a 512-entry ring.
