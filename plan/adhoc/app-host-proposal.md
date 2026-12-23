# Proposal: from hello-web to a framework for applications

- Status: scheduled (2026-12-23, the owner): A1, B1, B2, A2, A3 and the collector as
  phase 12i, milestone M5b, after M5 and before M6; the Windows web host in phase 13g;
  B3's order in 12d. Nothing here is built
- Date: 2026-12-23
- Author: Claude, at the owner's request
- Read at: `57390cc0f` (`origin/main`)
- Would amend: decisions 0104 (host options), 0108 (items 8 to 12, the NTP clock), 0116
  (amendment A1, the host view and metrics) and 0117 (which events routes are allowed)
- Would touch: `platforms/web-host/`, `libraries/net/web/`, `libraries/net/web-json/`,
  `libraries/net/ntp/`, `examples/hello-web/`, `examples/web-app/`, and a new example

## The questions

The owner, 2026-12-23:

1. Many libraries use the `web` namespace to integrate into the web framework. Is that
   scaling, and are these really web integration points?
2. A Windows web host should be added with the IOCP and Registered I/O work.
3. Do these components serve only hello-web, or are they usable in a real application? The
   proposal should turn the framework from a toy into something properly usable.

## Answer

**The core is sound, and the framework around it is shaped to one application.** Routing,
typed binding, the HTTP server and the network stack under them are general. What
surrounds them was built as hello-web needed it, and hello-web is the only application
outside the tests that uses `web::run`.

An ordinary service cannot be written on it today, for three reasons:

- **An application is only a set of handlers.** It cannot run a background job, sleep in a
  handler, open a connection of its own, write to the event log, add to `/metrics` or read
  a setting. The host does all of these for itself and offers none of them.
- **The framework stops at routing.** It has no filters, so no authentication shared by a
  group of routes. It has no redirect, no error with a body, no binary response and no
  streamed response except server-sent events.
- **A few things are wrong, not just missing.** The worst: adding a JSON route to a table
  silently empties the request body another handler was reading.

The proposal has two parts. They share one idea: **the application gets what the host's
own parts have.**

| Part | Steps |
|---|---|
| **A. The host** | A1 one composition class, with application services in it; A2 the clock moves to `ntp`; A3 a `vtr::app` layer below `web` |
| **B. The framework** | B1 fix what is wrong; B2 what every service needs; B3 what many services need |

The test for both is **a second example application**, unlike hello-web on purpose. It is
written first, as the application's author would want to write it, and the work is done
when it builds and passes unchanged on every host.

**The plan has this very late.** The framework's open items are in phase 12d, which is
milestone M18, after all the Raspberry Pi, microcontroller and board milestones (M8 to
M17). The main decision this proposal asks for is to bring A1, B1 and B2 forward.

## Where the framework stands

### What is good, and should stay

- **Routes checked at compile time.** Overlapping routes, a capture without a parameter
  and a missing state object are compile errors.
- **Typed binding.** Captures, queries, JSON bodies and state arrive as parameters, and a
  bad one never reaches the handler.
- **Declared outcomes.** `web::result<item, not_found_t>` says what a handler can answer.
- **Coroutine handlers** with cancellation when the client goes, and per-request arenas.
- **The same source** as a Linux process, a bootable image and a simulated twin. Few
  frameworks can offer this, and it is the reason to finish the rest.
- **The application's side of `web::run`.** It is short, takes options in any order and
  refuses a bad set at compile time.
- **Pay-for-use,** held by footprint gates.

### What is wrong

These come first. They mislead an application that does nothing unusual.

| Defect | Detail |
|---|---|
| A handler's `rq.body` depends on the other routes | One typed body parameter anywhere makes the whole table a pulling handler (`pulls_body = body_routes`), and `http` then leaves `body` empty for every route. A handler that read raw bytes sees none, with no error |
| An events route cannot refuse a request | Its head is sent before its handler runs (decision 0117), so a log stream cannot answer 401 or 404. hello-web's `/log` is open to anyone who can reach it |
| `web::unauthorized()` is not a valid 401 | RFC 9110 15.5.2 requires a `WWW-Authenticate` field. The result has no way to give one, and the status line reads "401 Status" |
| A request with a body is not watched | If its client goes, the handler runs to the end (a known item, WEB-4) |
| The README says fallback routes are refused | A catch-all beside specific routes compiles and works. It has a trap of its own: a GET of a POST-only path reaches the fallback, where it was 405 |

### What an application cannot do

"By hand" means the handler can do it, by taking the raw request or response.

**With the host:**

| Need | Today |
|---|---|
| A background job | none through `web::run`; web-app's UEFI host starts an `App`'s `run(stop)`, so the idea exists |
| Sleep, or time out a call | no timers: the host binds only its fetcher, its clock and its counters |
| Open a TCP connection or UDP socket | none |
| Call another service | `web::fetcher`: GET, plain HTTP, no request fields, 4 KB of body by default |
| Write a log line | none; the logger belongs to the host |
| Add to `/metrics` | none; `server_metrics` is a closed struct |
| Read settings at start | none; Linux has five fixed flags, UEFI none |
| Set the server's timeouts and sizes | none; `web_host::server_config()` returns the defaults |
| Choose names from settings | none; the mDNS label and NTP servers must be literals |
| A certificate from files | the Linux library can; `web::run` does not connect it (open in 12d) |
| Finish requests before stopping | none; the stop reaches running handlers at once (open in 12b) |
| Use more than one core | none; `examples/multicore-http` shows the design outside `web` |

**In requests:**

| Need | Today |
|---|---|
| Authentication on a group of routes | none: each handler checks for itself |
| A request field as a parameter | by hand |
| A body as bytes, whole or streamed | by hand, with the first defect above |
| A form, or an uploaded file | none (multipart is open in 12d) |
| A body on DELETE | compile error |
| An enum or `double` in a query | a type of one's own with `from_text`; neither works directly |
| Cookies | by hand, no parser |

**In responses:**

| Need | Today |
|---|---|
| An error with a JSON body | compile error: only a bare status |
| One form for all errors | mixed: a bad body is `problem+json`, every other refusal is plain text, and only the 500 can be replaced |
| A redirect | by hand |
| Binary content, or a type chosen at run time | by hand |
| A field beside the result | by hand, and it costs the prepared head (decision 0115 is accepted, not built) |
| A large or generated response, streamed | none; the whole response is held first |
| Static files, compression, caching | none (open in 12d) |
| WebSockets | none (open in 11e) |

**In development:**

| Need | Today |
|---|---|
| Test one's own handlers | no public support; `web`'s fixture is private to its tests |
| State behind an interface, for a test double | state is matched by exact type, so a base class does not bind |
| An API description | none (OpenAPI is open in 12d) |

**Maturity.** `http`, `mdns`, `dhcp` and `netstack` are at preview (0.4.0). `web`,
`web-json`, `http2`, `http3`, `quic` and `tls` are experimental (0.1.0), and `tls` says it
is not reviewed for production use. This proposal changes none of that. A usable framework
still needs that review before anyone faces the internet with it.

## The second application

A device collector, in examples/collector/. It is chosen to need what hello-web does not,
and to have none of hello-web's display.

- Devices POST readings as JSON, and upload batches larger than memory should hold.
- A device proves itself with a token. A user's token reads, and only an operator's token
  deletes.
- Readings are listed by device and time range, and streamed as a large export.
- A live feed per device, for authorized users only.
- A background job drops old readings, and forwards summaries to another service by an
  HTTPS POST.
- It has its own counters in `/metrics` and its own lines in the log.
- Tokens, retention, the upstream and the server's timeouts are read at start.

How it might read. Every name not in the tree is a sketch:

```cpp
struct settings {
  std::string_view upstream;                  // no default: starting without it fails
  std::uint32_t retention_hours = 48;
  app::secret device_key;                     // never written to a log
  static constexpr auto json = vtr::json::fields(/* ... */);
};

// A filter: its result is what the routes under it may bind.
web::result<caller, web::unauthorized_t> authenticate(web::field<"authorization"> given,
                                                      const settings& cfg);

web::result<web::accepted_t, web::problem> add(const caller& who, readings& db, reading posted);
web::handler_task<web::no_content_t> batch(const caller& who, readings& db,
                                           web::body_reader& body);
vtr::task<void> feed(web::event_writer& events, const caller& who, readings& db,
                     std::uint32_t device);

struct api : web::routes<
  web::get<"/health", health>,
  web::group<"/v1", web::filter<authenticate>,
    web::post<"/readings", add>,
    web::post<"/readings/batch", batch>,
    web::get<"/devices/{id}/export", export_all>,
    web::events<"/devices/{id}/feed", feed>>> {};

int vtr::platform::app_main() noexcept {
  return web::run<api>(app::config<settings>{}, readings{}, sweeper{},
                       web::https{}, app::event_log{}, web::metrics{});
}
```

It keeps its readings in memory. Storage that survives a restart is phase 12e's
transactional store (M18), and this proposal does not bring that forward. **Until it
lands, "properly usable" excludes any service that must keep its own data**, unless that
service sends it elsewhere. No database client is planned.

## Part A: the host

### What is there today

`web::run` takes 13 host options. Eight are not web:

| Option | Web? | Why |
|---|---|---|
| `https`, `h2`, `h3` | yes | how the route table is served |
| `connection_limit` | yes | the HTTP server's budget |
| `metrics` | partly | an HTTP route, over counters of the stack, DHCP and mDNS |
| `ntp`, `stability` | no | a disciplined clock and its statistics |
| `mdns`, `ipv6`, `link_local` | no | the machine's names and addresses |
| `event_log` | no | a logger and its sinks; request lines are one source |
| `live_log` | no | a log sink; the event stream that serves it is web |
| `test_services` | no | TCP discard and chargen (RFC 863, 864) |

The protocol libraries are clean: `ntp`, `mdns`, `dhcp6`, `linklocal`, `log` and
`stability` do not know `web` exists. The names are added in `platforms/web-host/`, where
most of the code serving these options does not reach HTTP. The one case in a library is
`web::wall_clock`, a clock disciplined by NTP with leap seconds, holdover and RTC seeding.
It is why `libraries/net/web/CMakeLists.txt` lists `ntp` and `timebase`.

The misplaced names are the visible part. The larger cost is that each host connects the
options to each other by hand:

| Root | Code lines | How it connects parts |
|---|---|---|
| sim, `vtr/web/app.hpp` | 336 | 11 `if constexpr` branches on options |
| UEFI, `uefi_services.hpp` | 277 | 15 such branches, most of them the same ones |
| Linux, `vtr/web/app.hpp` | 404 | its own scheme of `bool` parameters and `no_*_part` classes |

Consequences:

- **An option is a wide change.** The main commit adding each touched 10 to 13 files under
  `platforms/web-host/`.
- **The twin is not the image's composition.** `.claude/rules/compositions.md` says they
  share one class. Here they are two, so a wiring mistake in one is not seen by the other.
- **Closed lists.** `host_view` has a hook per feature and `server_metrics` names every
  source. This is also why an application can add nothing.

`list_pools` already does it the other way: each part adds its pools to a registry, and
the root names none. A1 extends that to the rest.

**Pressure from the plan:** a fourth host (Windows, M9), up to three encrypted DNS
transports (M7), and ACME, OpenTelemetry and several interfaces (M18), each described as
an option of `web::run`.

### A1: one composition class, with the application in it

**One set class.** One template replaces `bundle`, `option_services` and `run_with`. What
differs between hosts goes in a host type it takes as a parameter: socket and listener
types, keys from entropy, the DNS servers now, the time at boot, where the ready line
goes, and how the program starts and stops.

**Parts connect themselves.** Once every part is built, the set calls `connect(set)` on
each part that has it, and a part looks up what it needs:

```cpp
// In the HTTPS part: its certificate follows the name mDNS answers for.
template <class Set>
void connect(Set& set) {
  if constexpr (Set::template has<mdns>)
    set.template part<mdns>().watch_names(&option_part::named, this);
}
```

A rule about a pair of options is then written once, in the part that cares. Options also
state what they require (`web::h2` needs `web::https`), and one check in the set replaces
the assertions in each host.

**A state object may be a service.** The set treats the objects given to `run` exactly as
it treats its own parts. Each of these members is optional, found by its shape, and costs
nothing when absent:

| Member | What it gives |
|---|---|
| `task<void> run(io::cancel_token)` | started with the server, stopped with it |
| `connect(set)` | other parts and host services |
| `metrics_name` and `metrics()` | an object in `/metrics`, from a described type |

```cpp
struct sweeper {
  static constexpr std::string_view metrics_name = "sweeper";
  sweep_counts metrics() const noexcept;
  template <class Set> void connect(Set& set);  // timers, the log, the readings
  vtr::task<void> run(vtr::io::cancel_token stop);
};
```

There is nothing to register and no base class. The host's own parts report metrics the
same way, so `server_metrics` and its `fill_*` functions go.

What happens when a service fails needs a rule. I propose: a service whose `run` throws is
logged and stops the program, unless it catches the failure itself. A job that has died
unnoticed is worse than a restart.

**Host services a handler or service can name.** The fetcher is already built only when a
route names it (`web::binds_state`). The same rule covers the rest:

| Name | What |
|---|---|
| `app::timers` | sleep and deadlines |
| `app::logger` | the event log, at the application's own categories |
| `app::connector`, `app::datagrams` | outgoing TCP by name, UDP |
| `app::random` | a generator seeded from entropy |
| `web::client` | HTTP and HTTPS requests; see B2 |

**Settings.** `app::config<T>` reads a described type at start and binds it as
`const T&`:

- On Linux, and later Windows: a JSON file named on the command line, then environment
  variables, then flags. The last one given wins.
- On UEFI: a file beside the image on the boot volume. Phase 12b's configuration store
  replaces that later without changing the application.
- In the twin: given by the test.
- A member with no default that is not given stops the program with a message naming it.
  This keeps the tree's rule that secrets have no default.

The server's own limits and timeouts are read the same way. `INTENT.md` already asks for
that: they are "set at run time and can go as high as the machine allows".

**One NTP part for both native hosts, and one set of parts where the OS owns the
network.** Linux's NTP, mDNS and test-service parts become templates over the host type's
sockets, so that Windows uses them too.

### A2: the clock moves to `ntp`

| Now | Then |
|---|---|
| `web::wall_clock`, `wall_time`, `time_quality` | `ntp::wall_clock`, `ntp::wall_time`, `ntp::time_quality` |
| `web::time_status`, `time_source`, `replaced_time_source` | `ntp::service_status` and its parts |
| `time_page.hpp` in `web`, `time_json.hpp` in `web-json` | `platforms/web-host/`, beside `stability_json` and `metrics_json` |

`web` keeps the `date_source` concept. It is matched by shape, so the router needs no NTP
type, and `web` drops `ntp` and `timebase`. `ntp` is header-only today and the clock has a
source file, so `ntp` becomes a compiled library or takes the clock inline.

### A3: `vtr::app` below `web`

A new header set, platforms/app-host/, with namespace `vtr::app`:

| Goes to `app` | Stays in `web` |
|---|---|
| the option mechanism, the set class, services, settings | `run`, routes, filters, results, handlers |
| `ntp`, `stability`, `mdns`, `ipv6`, `link_local` | `https`, `h2`, `h3`, Alt-Svc |
| `event_log`, `live_log`'s feed, the status line | request lines, `log_stream` |
| `test_services` | `connection_limit` |
| the metrics hook, stack and pool gauges | `metrics_json`, HTTP and router counters |
| the machines (UEFI, Hyper-V, Linux, simulated) | the web server, as one part of the set |

**The test for where a name goes:** would a program with no HTTP server want it? If so it
is `app`. **The rule:** `app-host` includes nothing from `vtr/http/` or `vtr/web/`. It
needs a check; `tools/check-deps/rules.json` names neither header set today.

**This step matters more now.** In the first draft it was about clarity. With services and
settings, `app` becomes something applications use directly, and those names should be
right the first time. So the new names in A1 start in `vtr::app`, and A3 moves the old
ones to join them.

**Hard parts:** the event log's three request functions move to `web`. `bulk.hpp` uses
`http::spawn_started`, which moves down to `async-io` or `executor`. Inside `vtr::app`,
`ntp` and `mdns` hide the libraries of the same name, which is confined to host code.

**`app::run` is close, and still not proposed.** The set class would run without a web
server. It waits for a program that needs it (question 2).

## Part B: the framework

### B1: fix what is wrong

1. **One rule for bodies.** A handler gets a body only through a parameter that asks for
   one: a described type, `web::body_bytes` (whole, limited) or `web::body_reader&` (as it
   arrives). What a handler sees then never depends on another route. A handler that takes
   the raw request and reads `body` is changed to the parameter. A route without a body
   parameter costs what it does today.
2. **Events routes can refuse.** Filters (B2) run before the head is sent, so the refusal
   is an ordinary response. Decision 0117's early head stays, because it is what makes a
   browser's `EventSource` open at once. Events routes also gain captures.
3. **A valid 401.** `unauthorized` names its challenge at compile time
   (`web::unauthorized<"Bearer">`), and the bare form goes. The status line uses the
   standard reason for every status the framework can answer.
4. **The peer watch covers requests with a body,** closing WEB-4's open part.
5. **The README describes fallbacks as they are,** and a fallback no longer hides a 405.

### B2: what every service needs

**Filters.** This is the central piece. A filter is a function with a handler's binding
rules. Its result is what the routes under it may take as a parameter:

```cpp
web::result<caller, web::unauthorized_t> authenticate(web::field<"authorization">, ...);
```

- If it returns the value, the next filter or the handler runs and can bind
  `const caller&`.
- If it returns an outcome, that is the response, and the body is never read.
- It may be a coroutine, so it can ask another service.
- **A handler that takes `const caller&` outside such a group does not compile.** A route
  cannot forget its authentication, which most frameworks cannot promise.
- A group without filters has no code for them.

This differs from the plan's sketch (`research/web-minimal-api.md`), where a filter has
`before(request, response) -> bool` and an optional `after`. That form cannot pass a value
on or be checked. I would leave `after` out until something needs it: request logging and
metrics are the host's, and response fields are decision 0115's.

**Errors in one form.**

- A result's alternatives may be any type with a status and a body, not only bare
  statuses. `web::problem` (RFC 9457) is the ready-made one.
- One state object may write every refusal, as `web::error_handler` does for the 500. With
  JSON included, `web::problem_errors{}` makes them all `problem+json`.

**Parameters:** `web::field<"name">`, `web::required_field<"name">`,
`web::cookie<"name">`, `web::form<T>` for URL-encoded forms, enums and `double` in
queries, and a body on DELETE.

**Results:** `web::see_other(location)` and the other redirects, `web::accepted`,
`web::bytes{data, "image/png"}`, and decision 0115's response fields, which are already
accepted.

**Streamed responses.** A handler that takes `web::response_writer&` writes as it goes,
under the same back-pressure as an events route. Unlike an events route it sends its head
on the first write, so it can still answer 404 before then. This is the response half of
the standing rule that "Bodies stream; buffering is the handler's choice".

**An outgoing client.** `web::client` replaces the fetcher: any method, fields, a body
(described or bytes), HTTPS with certificate checking, a deadline per request, and
connections kept open and reused. The parts exist (`http::client`, `tls-stream`,
`dns::connector`) and are not joined. Certificate checking needs trusted roots, which an
image must carry: a question of its own, for its decision record.

**Stopping cleanly.** On a stop the listener closes at once, running requests get a
configured time to finish, and then they are cancelled. Services stop after requests do.
The health route reports "not ready" from the start of the stop.

**Testing.** A public `vtr/web/testing/` with two levels: call the route table directly
and read the answer, or run the whole application in the simulated twin with a client.
Both exist privately today. State bound through a base class
(`web::as<repository>(fake)`) lets a test replace a dependency.

### B3: what many services need

These are already plan items in 11e, 12b and 12d. The proposal is only their order and the
filter or stream each one builds on:

1. Static files with conditional and range requests, on streamed responses.
2. Compression, as a property of a route or group.
3. Multipart uploads, on `web::body_reader`.
4. More than one core: one set per core, as `examples/multicore-http` does. State shared
   between cores needs a design first.
5. WebSockets, with authentication by the same filters.
6. OpenAPI, from the route types. Filters and declared errors make it more complete than
   it could be now.
7. ACME and OpenTelemetry, which arrive as services of A1.
8. Sessions and cross-origin rules, as filters. HTTP caching last.

**Not proposed:** HTML templates, an object-relational layer, or dependency injection
beyond binding by type.

## The Windows host

The goal: an unchanged `hello.cpp` builds as a Windows program with the features the Linux
process has, except where this section names a gap. This is my reading of the owner's
direction, by the standard they set for Hyper-V.

The backends are in place on the `windows` branch (read at `afb456494`, not yet in main):
`iocp` and `rio` pass the shared contracts, and http, http2, tls, quic, dns and ntp run
over `iocp` unchanged. What a host needs beyond them:

| Need | On Linux | On Windows today |
|---|---|---|
| Portable libraries | all | `web`, `web-json`, `json`, `log`, `mdns`, `http3`, `qpack`, `stability` are not in the registry's Windows list |
| Entropy | `random-linux` | a stand-in in the branch's tests; a component is an open item |
| Waking the loop from another thread | not needed | **not possible**; an open item (a doorbell) |
| Stopping | signals | Ctrl+C and console close arrive on another thread: needs the doorbell |
| Address and route changes | rtnetlink | change callbacks, also on another thread: needs the doorbell |
| Name servers | `/etc/resolv.conf` | to be read from the IP Helper API |
| The log's sink | `log-linux`, which never blocks | none; a console write can block |
| `web::fetcher` | `dns::connector` | `vtr/dns/connect.hpp` does not compile there; an open item |
| mDNS on port 5353 | shared with avahi | `iocp` can share a port, but Windows' own responder uses it, and multicast is untested |
| The error page's stack trace | captured at `__cxa_throw` | the Microsoft ABI throws another way: no trace at first |

**IOCP or Registered I/O.** The host type names its stream and datagram types, so both are
one host with two backends. I would make IOCP the default and Registered I/O a build
choice: its measured gain is for small exchanges (11 to 22%) and UDP bursts (40%), with 2%
on bulk TCP, and it has costs an ordinary host should not take unasked. An idle connection
holds a buffer, and a close can end in a reset, bounded by `close_wait`, which has no
default and which the host must set. HTTP/3 over its UDP sockets is the case to measure
first.

**What Windows cannot check.** Footprint gates do not run there (decision 0210 item 8).
Pay-for-use is held by the Linux gates, which cover the shared set class once A1 is done
and would not cover a separate Windows root.

**Tests.** The simulated twin is shared. hello-web's Linux tests need a Windows run over
loopback: each route over HTTP/1.1, HTTP/2 and HTTP/3, on both backends. The branch's
tests bind to loopback only, so mDNS and Registered I/O on a real network need a separate
decision.

**Draft plan item**, for phase 13g, "Windows I/O backends":

```markdown
- [ ] A Windows web host (the owner, 2026-12-23: "a windows web host should be added with
      iocp/rio work"): `hello.cpp`, unchanged, as a Windows program.
  - [ ] The doorbell: another thread wakes the port (decision 0029's counterpart).
  - [ ] An entropy component, `random-linux`'s counterpart.
  - [ ] `web`, `web-json`, `json`, `log`, `mdns`, `http3`, `qpack`, `stability` and what
        they need, in the registry's Windows list; `vtr/dns/connect.hpp` compiling there.
  - [ ] A console log sink that never blocks the loop.
  - [ ] Name servers, interface addresses and their changes, from Windows.
  - [ ] The composition over `iocp`, on the hosts' shared set class.
  - [ ] The same over `rio`, chosen at build time, with numbers for both.
  - [ ] hello-web's tests on Windows; each feature seen, or named as not seen.
```

The first five do not touch the web hosts, so they can start now. The composition waits
for A1.

## Order

| Order | Work | Size | Why there |
|---|---|---|---|
| 1 | The collector's source, as a specification | S | settles the API on paper before anything is built |
| 2 | B1, the defects | M | small, and they mislead people now |
| 3 | A1, the set class, services and settings | L | the Windows host and M7's options build on it |
| 4 | The Windows composition | M | the test of A1: a new host with no wiring of its own |
| 5 | B2, filters first, then errors, streaming and the client | L | filters shape everything after them |
| 6 | A2 and A3, the moves | M | mechanical; before more applications use the old names |
| 7 | B3 | by item | each is separate |

**Sizes** use the plan's own letters. I have not estimated time.

**Placement.** The recommendation:

- **Nothing in the web hosts during M5.** It has open items there, and this would conflict
  with each. The Windows host's first five sub-items can go on beside it.
- **B1 and A1 at the start of M6,** before its numbers are recorded, so they are not taken
  twice.
- **B2, A2 and A3 as a milestone of their own after M7,** reached when the collector
  passes its tests on every host. This is what moves work ahead of M8 to M17.
- **B3 stays in M18.**

## Alternatives

- **Leave the framework at M18.** Nothing is broken for hello-web. The boards would be
  brought up with hello-web alone, and problems in the API would surface after ten more
  milestones had been built on it.
- **Part A only.** Fixes the structure and lets an application run jobs. It still could
  not authenticate a group of routes, so it would not be usable.
- **Part B only.** Better handlers, and an application still could not sleep or log.
- **Write the Windows host first, then unify.** About 400 lines of wiring to be thrown
  away, and four roots to unify in place of three.
- **Let applications use the libraries directly,** without `web::run`, as web-app does. It
  works today, but every application then writes its own host, once per system.
- **Run-time middleware and registration,** as most frameworks have. More familiar, and it
  can be loaded from settings. It costs an indirect call per layer and links what it
  registers, and a missing filter is found in production rather than by the compiler.

## Cost and risk

**Size of the renames** (A2 and A3). Uses of the `web::` names that would move, comments
included:

| Area | Uses | Files |
|---|---|---|
| `platforms/` | 589 | 77 |
| `examples/` | 256 | 37 |
| `libraries/` | 84 | 11 |
| `tests/` | 13 | 2 |
| `plan/`, `design/`, `showcases/` | 205 | 36 |

The records in `design/` and `plan/` would keep the old names, with a note in the new
decision, so most of the last row is not work.

**Risks:**

- **Compile time.** 200 routes take 11 to 14 s today. Filters add types to every route, so
  the router's compile benchmark needs a case with filters, and a limit agreed first.
- **Error messages.** More compile-time checking means more ways to fail. Each new rule
  needs a readable `static_assert` and a test that must not compile, as routes have.
- **Footprint gates can pass for the wrong reason.** `--forbid "wall_clock"` and others
  match symbol names. After a rename they match nothing and still pass. Every renamed
  symbol's `--forbid` changes in the same commit, and is shown to fail once on an image
  that has the feature.
- **Mutation specs quote source text,** so hello-web's and `web`'s need the same edits.
- **Image size.** One set class may inline differently. Take `footprint.py` numbers before
  and after for `hello_web` and `hello_minimal`.
- **API churn.** `web` is experimental and has one application, so changes are cheap now.
  Each new application makes them dearer.
- **Authentication code is security code.** Filters, tokens and the HTTPS client need an
  adversarial review of their own, and token comparison must take constant time.

## How it would be accepted

- **The collector** builds from one source as a Linux process, a UEFI image, a twin and,
  after its host exists, a Windows program. Its tests cover each need in the tables above
  that B1 and B2 claim, with a failure case for each.
- **It includes no host header and has no `#if` for a host.**
- **A1:** no root names an option other than the server's own. The simulated and UEFI
  hosts instantiate the same class. hello-web's tests pass unchanged, apart from those
  that name the replaced types. Images are no larger, or the difference is explained.
- **A2:** `web` builds without `ntp` and `timebase`.
- **A3:** a check fails when `app-host` includes `vtr/http/` or `vtr/web/`.
- **B1:** each defect has a test that fails today.
- **B2:** a route that needs a caller and has no filter does not compile, and an
  application that uses none of B2 is no larger.
- **Someone else can use it.** A guide takes a reader from an empty directory to a running
  service with authentication and a background job. A person or a fresh session follows it
  using only the documentation, and what stops them is fixed.

## What was checked, and what was not

- **By reading the source:** the counts, the tables of what is missing, and the defects.
  "Code lines" drop comments and very short lines, so treat them as approximate. The
  Windows table comes from the branch's READMEs, decisions, registry and plan items.
- **By small throwaway programs,** outside the repository, before the owner limited this
  session to static analysis:
  - The empty `rq.body`, the "401 Status" line and the fallback's behaviour were seen on a
    simulated HTTP/1.1 connection (GCC 14).
  - The rows marked "compile error" and most of those marked "by hand" were tried against
    the real headers.
  - An application can already write a guard that passes a caller to a plain handler. So
    filters at compile time are practical, but it does not work for events routes, and
    coroutine handlers were not tried.
  - A state object with `run`, `connect` and `metrics` worked in a 40-line model of the
    set class, on GCC 14 and Clang 20. It is not the real hosts.
- **Not checked:** any image's size, HTTP/2 or HTTP/3 for the defects, compile time with
  filters, or anything on Windows.
- **Not designed in detail:** settings on UEFI, trusted roots, state shared between cores,
  and A1 on Linux, whose server is built before the ring and closed after it.

## Questions for the owner

1. **Should this come before the hardware milestones?** The recommendation is a milestone
   after M7. The cost is that the Raspberry Pi work, and all that follows it, starts
   later.
2. **What do you picture people building with this?** The collector is my guess at a
   typical service. If you have a real one in mind, it would be a better second
   application. If it has no web server, `app::run` should be designed with it.
