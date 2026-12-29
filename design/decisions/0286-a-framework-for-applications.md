# 0286: From hello-web to a framework for applications

- Status: proposed (the owner has not accepted it; the proposal it records is Claude's)
- Date: 2026-12-28
- Phase: 12i
- Governs: `libraries/net/web/`, `libraries/net/web-json/`, `libraries/net/ntp/`,
  `platforms/web-host/`, `examples/hello-web/`, `examples/collector/`,
  `tools/check-deps/rules.json`

## Context

The owner, 2026-12-23, on the components around the framework: "the proposal should turn
the framework from a toy into something properly usable" (quoted in
`plan/phase-12i-application-framework.md`). Asked where that work should go, the owner
chose "All right after M5" (2026-12-23), placing phase 12i as milestone M5b, after M5 and
before M6's performance measurements, which then measure the final shape.

That placement and the wish for a properly usable framework are the owner's. The design
in this record is the proposal's (`plan/adhoc/app-host-proposal.md`, Claude, written at
the owner's request); its details are Claude's proposals, not the owner's confirmed
words. This record is proposed until the owner accepts it.

The proposal finds the core sound (compile-time route tables, typed binding, declared
outcomes, coroutine handlers, request arenas, one source on every host, pay-for-use) and
the surrounding framework shaped to one application, hello-web, the only application
outside tests that uses `web::run`. An ordinary service cannot run a background job, sleep
or time out a call, open a connection, write a log line, add to `/metrics`, read a
setting, set the server's limits, or authenticate a group of routes. A few things are
also wrong rather than missing, among them the raw request body depending on the other
routes of a table, an events route unable to refuse a request, a 401 without
`WWW-Authenticate` or a standard reason, a request with a body not watched, and a
fallback route hiding a 405. The hosts connect parts by hand in three places (`bundle`,
`option_services`, `run_with`), with 11, 15 and its own scheme of branches, so a new
option touches 10 to 13 files under `platforms/web-host/` and the twin is not the image's
composition. The clock disciplined by NTP sits in `web`, though nothing about it is HTTP.
The application's names sit in `web` though a program with no web server would want many
of them.

The test of the redesign is the collector, a second application unlike hello-web, written
first as its author wants it (`examples/collector/README.md` and `collector.cpp`) and
built unchanged on every host when the framework lands.

## Alternatives

- **Keep the framework as it is.** No new design. Every service that needs a job, a
  timer, settings or metrics writes host-specific code outside `web::run` (as the web
  app does on UEFI), and stays one application. The proposal's "what an application
  cannot do" tables are the cost.
- **A1: per-host option sets and hand wiring (today's shape).** Each host keeps its own
  set and connects options to each other; another host duplicates the wiring again (the
  Windows host is coming). Rejected by the proposal: one set class over a host type, parts
  that connect themselves (`connect(set)`), one requirement check.
- **A1: base classes or registration for services; host services always built.** A base
  class or a registry costs every state object and every program; always building host
  services breaks pay-for-use. Rejected: optional members found by shape
  (`run`, `connect`, `metrics_name`, `metrics()`), free when absent, and host services
  built only when named by a handler or service.
- **A1: failing service — log and keep running, or restart it.** A job that died silently
  is worse than a restart; restarting it unnoticed hides the failure and can repeat
  partial work. Chosen: a service whose `run` throws is logged and stops the program,
  unless it catches the failure itself.
- **A1: settings as hand-parsed flags or a generated config library.** Linux's five fixed
  flags and UEFI's none are what exists; a code generator or an outside library adds a
  dependency and tool. Chosen: `app::config<T>` over a described type, JSON file, then
  environment, then flags on Linux, a file on the boot volume on UEFI, the test in the
  twin; missing members with no default stop the start naming them.
- **A2: keep the NTP clock and time pages in `web`.** Avoids moving types and headers,
  but makes `web` depend on `ntp` and `timebase` for something no HTTP route needs.
  Chosen: move the clock types to `ntp`, the time pages to `platforms/web-host/`, leave
  `web` only the `date_source` concept it matches by shape.
- **A3: leave the application names in `web`, or make a separate app layer without a
  dependency check.** Leaving them repeats the misplacement A2 fixes; a new layer with no
  rule drifts back into HTTP. Chosen: `vtr::app` below `web`, the test "would a program
  with no HTTP server want it?", and a rule in `tools/check-deps/rules.json` that
  `app-host` includes nothing from `vtr/http/` or `vtr/web/`.
- **B1's events item: send no head before the handler, or let a filter refuse before the
  head.** Removing the early head makes a filter refusal ordinary but delays a browser's
  `EventSource` opening until the handler's first event. Chosen: filters run before the
  head, so a refusal is an ordinary response, and decision 0117's early head stays for
  the accepted stream. Events routes gain captures by the ordinary matcher rather than a
  literal-path special case.
- **`app::run` without a web server.** The set class could run without one, but no
  program asks for it yet; the proposal does not include it (the owner's question 2 on
  what people build is open). Not proposed now.

## Decision

The proposal's design for A1 to A3, B1's events item, and the failing-service rule. Each
amends the earlier records named; the amending entries there point here.

- **1. A1, one set class over a host type.** One template replaces `bundle`,
  `option_services` and `run_with` in the hosts. What differs between machines is a host
  type it takes as a parameter: socket and listener types, keys from entropy, the DNS
  servers now, the time at boot, where the ready line goes, and how the program starts and
  stops. One set serves the Linux host, the UEFI hosts and the simulated twin, and later
  the Windows host, instead of a per-host composition for each.
- **2. A1, parts connect themselves and options state their requirements.** Once every
  part is built, the set calls `connect(set)` on each part that has it; a part looks up
  what it needs in the set (for example the HTTPS part's certificate follows the name mDNS
  answers for). A rule about a pair of options is written once, in the part that cares.
  Options state what they require (`web::h2` needs `web::https`), and one check in the set
  replaces the assertions each host makes. Pay-for-use holds: a part exists only when its
  option or a named service is selected, and its code is compiled only then.
- **3. A1, a state object may be a service.** The set treats the objects given to `run`
  as it treats its own parts. Three members of a state object are optional, found by
  shape and costing nothing when absent: `task<void> run(io::cancel_token)` (started with
  the server, stopped with it); `connect(set)` (other parts and host services); and
  `metrics_name` with `metrics()` (an object in `/metrics`, from a described type). There
  is no base class and no registration. The host's own parts report metrics the same way:
  `server_metrics` and its `fill_*` functions go. Host services are named by a handler or
  service and built only when named: `app::timers` (sleep and deadlines), `app::logger`
  (the event log at the application's categories), `app::connector` and `app::datagrams`
  (outgoing TCP by name, UDP), `app::random` (seeded from entropy), and `web::client`
  (item 21). This amends decision 0116 amendment A1's host view and metrics hook.
- **4. A1, settings read at start.** `app::config<T>` reads a described type at start and
  binds it as `const T&`. On Linux, and later Windows: a JSON file named on the command
  line, then environment variables, then flags; the last one given wins. On UEFI: a file
  beside the image on the boot volume, until phase 12b's configuration store replaces it
  without changing the application. In the twin: given by the test. A member with no
  default that is not given stops the program with a message naming it, keeping the rule
  that secrets have no default. The server's own limits and timeouts are read the same
  way, as `INTENT.md` asks: set at run time and as high as the machine allows.
- **5. A1, the failing-service rule.** A service whose `run` throws is logged and stops
  the program, unless it catches the failure itself. The framework catches a failure
  escaping a service's `run`, logs it with the service's name, and stops the program; it
  does not restart the service unnoticed. A failure the service handles (a failed
  upstream request, a retry it reports) is the service's own to catch and keep going.
  This rule is the proposal's, not one the owner confirmed; it is stated whole here so
  the framework and applications can rely on it.
- **6. A1, one NTP part for both native hosts, and templated OS parts.** Linux's NTP,
  mDNS and test-service parts become templates over the host type's sockets, so Windows
  uses them too; one NTP part serves both native hosts.
- **7. A2, the clock moves to `ntp`.** `web::wall_clock`, `web::wall_time` and
  `web::time_quality` become `ntp::wall_clock`, `ntp::wall_time` and
  `ntp::time_quality`; `web::time_status`, `web::time_source` and
  `web::replaced_time_source` become `ntp::service_status` and its parts. `time_page.hpp`
  moves out of `web` and `time_json.hpp` out of `web-json` to `platforms/web-host/`,
  beside `stability_json` and `metrics_json`. `web` keeps the `date_source` concept,
  which is matched by shape, so the router names no NTP type; `web` drops its `ntp` and
  `timebase` dependencies. `ntp` is header-only today and the clock has a source file, so
  `ntp` becomes a compiled library or takes the clock inline. This amends decision 0108
  items 8 to 12.
- **8. A3, `vtr::app` below `web`.** A new header set under platforms/app-host/ (the
  path is not created yet) has namespace `vtr::app`. The test for a name: would a program
  with no HTTP server want it? If so it belongs to `app`; else it stays in `web`.
  - Goes to `app`: the option mechanism, the set class, services and settings; `ntp`,
    `stability`, `mdns`, `ipv6`, `link_local`; `event_log`, `live_log`'s feed and the
    status line; `test_services`; the metrics hook, stack and pool gauges; the machines
    (UEFI, Hyper-V, Linux, simulated).
  - Stays in `web`: `run`, routes, filters, results and handlers; `https`, `h2`, `h3`
    and Alt-Svc; request lines and `log_stream`; `connection_limit`; `metrics_json`, HTTP
    and router counters; the web server, as one part of the set.
  - The rule: `app-host` includes nothing from `vtr/http/` or `vtr/web/`, checked in
    `tools/check-deps/rules.json`, which names neither header set today. New names from
    A1 start in `vtr::app`, so they are right the first time. The event log's three
    request functions move to `web`; `bulk.hpp`'s use of `http::spawn_started` moves down
    to `async-io` or `executor`; inside `vtr::app`, the names `ntp` and `mdns` hide the
    libraries of the same name, confined to host code. `app::run` (without a web server)
    is not proposed.
- **9. A3 and A1, which old decisions this amends.** Decision 0104's per-host option
  parts, `web::mdns`/`web::test_services` names and UEFI `option_services` are replaced by
  items 1, 2 and 8; decision 0108 items 8 to 12 are amended by item 7, and its
  `web::event_log` option's home moves with item 8; decision 0116 amendment A1's host
  view and metrics hook is amended by item 3; decision 0117 items 2 and 6 are amended by
  item 10.
- **10. B1's events item: captures, and refusing before the head.** Events routes gain
  captures: an events route with a capture, such as
  `web::events<"/devices/{id}/feed", feed>`, takes the request the router's matcher
  selects for it, as a GET route with the same pattern does (escaped spellings, the
  capture's binding rules, the 405 and Allow choice), and the handler binds the capture
  as any handler does. Events routes can refuse a request as an ordinary response from a
  filter before the head is sent, once filters exist (B2); decision 0117's early head
  stays, because it is what makes a browser's `EventSource` open at once, and predicates
  and bodies on events routes stay unsupported. This amends decision 0117 item 2's
  literal-path rule (and item 6's note on the watch, as the matcher now selects the
  route).

## Consequences

- The collector (`examples/collector/`) is the acceptance target: one source with no host
  header and no `#if` for a host, building as a Linux process, UEFI image, twin and later
  Windows program. Its README lists the framework pieces it asks for beyond the proposal's
  named ones: an executor a state object can reach for its own waits (`app::executor`), a
  stop-state object for `/health` (`app::lifecycle`), a described server-settings type
  read through `app::config`, and start-up validation of settings beyond missing
  required members. Those are settled when A1 and B2 are built, not by this record.
- A1 removes duplicated host wiring and makes the twin's composition the image's; it
  costs one set template over the host type, and parts that used to be wired by their
  host must find each other through `connect(set)`.
- A2 makes `web` build without `ntp` and `timebase`; it moves types and pages that
  current code and tests name. `ntp` carries the clock's source as a compiled library or
  inline.
- A3 moves names applications and hosts use; old names in `web` are renamed, with their
  guides, guides' examples, mutation quotes and footprint `--forbid` entries changed in
  the same commits.
- B1's body, 401, peer-watch and fallback fixes are made under their own tests and are
  not decided here; the events capture and refusal rules only take effect with the
  route matcher and filters.
- A failing service now stops the program. A service with recoverable failures must
  catch them itself, as the collector's sweeper does for upstream delivery.
- `app::run` remains open until a program without a web server needs it (the owner's
  question 2 on what people build with this).

## Evidence

- The owner's words (2026-12-23) and choice of placement:
  `plan/phase-12i-application-framework.md`, which quotes "the proposal should turn the
  framework from a toy into something properly usable" and the choice "All right after
  M5".
- The proposal's forces, tables and design: `plan/adhoc/app-host-proposal.md` ("What is
  wrong", "What an application cannot do", "The second application", "Part A", "B1").
- The collector specification and source that exercise the needs:
  `examples/collector/README.md` and `examples/collector/collector.cpp`.
- The old rules amended here: decisions 0104, 0108 items 8 to 12 and 25, 0116 amendment
  A1, 0117 items 2 and 6.
