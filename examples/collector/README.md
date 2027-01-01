# collector

The second application for the web framework: a device-reading collector, written as its
author would want to write it. It is the target the application framework is built toward,
not a program that compiles yet: its source, `collector.cpp`, is in no build, and many of
the names it uses are things the framework must still give it (see "What the collector
asks of the framework"). It includes no host header and has no `#if` for a host: one
source is meant to build as a Linux process, a UEFI image, the simulated twin, and the
Windows host when it exists.

The proposal it comes from is `plan/adhoc/app-host-proposal.md` ("The second
application"), and its phase item is `plan/phase-12i-application-framework.md` item 1.

## The service

- Devices POST readings as JSON, one reading or a batch. A batch is streamed as it
  arrives and may be larger than memory.
- A token proves who is calling: a device's token uploads its own readings, a user's
  token reads, and only an operator's token deletes.
- Readings are listed by device and time range, and exported as a stream.
- A live feed per device streams new readings as server-sent events, for authorized
  users only.
- A background job drops readings past their retention and forwards a summary of them
  to another service by HTTPS POST.
- The service has its own counters in `/metrics` and its own lines in the log.
- Tokens, retention, the upstream, the batch line limit and the server's own limits and
  timeouts are read at start.

Readings are kept in memory only. Storage that survives a restart is the transactional
store of phase 12e (M18). The collector is single-core: handlers, the store and the
sweeper run on one executor, so no lock guards the store; B3's multicore work would
design sharing across cores.

## Settings, read at start

`app::config<settings>` reads the `settings` type at start and binds it as
`const settings&` to handlers and to a service's `connect(set)`: on Linux from a JSON
file named on the command line, then environment variables, then flags (the last one
given wins); on UEFI from a file beside the image on the boot volume; in the twin from
the test. A member with no default that is not given stops the start with a message
naming it. `app::secret` holds a setting's bytes without ever writing them to a log and
wipes them when it dies.

| Member | Default | Meaning |
|---|---|---|
| `upstream` | none | HTTPS URL that receives sweep summaries; the start fails without it |
| `retention_hours` | 48 | readings older than this, in hours, are dropped by the sweeper |
| `sweep_seconds` | 300 | time between sweeps |
| `max_batch_line` | 4096 | largest line of a batch upload, in bytes before its LF (memory held per batch is one line) |
| `device_key` | none | `app::secret`: HMAC-SHA-256 key that device tokens are made with |
| `user_token` | none | `app::secret`: bearer token of the user role |
| `operator_token` | none | `app::secret`: bearer token of the operator role |
| `server` | server defaults | `app::server_settings`: the HTTP server's limits and timeouts, read the same way and applied to the server part |

The source also has `settings::check()`, which refuses an empty `upstream` or a zero
retention, sweep interval or line limit at start; see the asks below. An empty secret
matches nothing (`crypto::hmac::verify` refuses an empty key and the source's token
comparison refuses an empty expected secret), so an empty token can never authenticate.

## Tokens and roles

Every route under `/v1` is behind the `authenticate` filter, which reads the
`Authorization` field. A bearer token is `Bearer <token>`; the scheme is compared
without case, and a token holds no whitespace.

| Role | Token | May do |
|---|---|---|
| `device` | `d.<id>.<tag>` | `POST /v1/readings`, `POST /v1/readings/batch`, for the one device `<id>` its token names |
| `user` | `user_token` | list readings, export, live feed |
| `operator` | `operator_token` | list readings, export, live feed, and delete a device's readings |

A device's token names the device; the reading JSON has no device member, so a device
cannot post for another one. `<id>` is a canonical decimal `std::uint32_t` from 1 up;
`<tag>` is 64 lowercase hex digits, the HMAC-SHA-256 of the text `d.<id>` (everything
before the last dot) under `device_key`. `vtr::crypto::hmac<vtr::crypto::sha256>::verify`
checks the tag in a time that does not say how much of it is right; the user and
operator tokens are compared with `vtr::crypto::equal`. A token is never logged.

- No `Authorization` field, a field that is not a bearer token, or a token matching no
  role is **401 Unauthorized**, with `WWW-Authenticate: Bearer` (line and field from
  `web::unauthorized<"Bearer">()` and the standard reason phrase).
- A valid token whose role does not allow the route (`require_device`,
  `require_reader` or `require_operator` filter) is **403 Forbidden**, as an RFC 9457
  problem.
- The filters run before an events route's head is sent, so a feed's 401, 403 and 404
  are ordinary responses, not an event stream that opens and ends.

## Routes and outcomes

Paths are relative to the server's root. `{id}` is a device id capture: a segment of
digits that fits `std::uint32_t` and is at least 1. As for any route, a non-digit segment
matches no route (404), an overflow or a bad percent escape is 400, and an escaped
spelling that decodes to the same id takes the route. With `web::problem_errors{}`
passed to `run`, every refusal the framework itself writes (400, 404, 405, 406, 413, 415
and 500 among them) is an RFC 9457 problem with `Content-Type: application/problem+json`;
handler outcomes are problems too.

| Route | Role | Success | Refusals and other outcomes |
|---|---|---|---|
| `GET /health` | none | 200 `application/json` `{"status":"ok"}` | 503 with `Retry-After` from the start of the stop ("not ready") |
| `POST /v1/readings` | device | 202 Accepted, no body | 400 malformed JSON or bad member, 401, 403, 413 body over the server's limit, 415 not `application/json` or `<type>/<x>+json`, 422 `reading::check()` refused |
| `POST /v1/readings/batch` | device | 204 No Content | 400 or 422 on a line (problem detail names the line), 401, 403, 413 a line longer than `max_batch_line`, 415 not `application/x-ndjson`, 503 the service stops before all of it has come, 507 no memory for the line buffer |
| `GET /v1/devices/{id}/readings?from=&to=` | user, operator | 200 `application/json` array of readings | 400 missing or non-numeric query, 400 `from > to`, 404 unknown device, 401, 403 |
| `GET /v1/devices/{id}/export?from=&to=` | user, operator | 200 `application/x-ndjson` stream of readings | 400 missing or non-numeric query, 400 `from > to`, 404 unknown device before the first write, 401, 403 |
| `GET /v1/devices/{id}/feed` | user, operator | 200 `text/event-stream` (events route; HEAD gets the head alone) | 400 bad capture, 404 unknown device before the head, 401, 403, 405 with `Allow: GET, HEAD` for other methods |
| `DELETE /v1/devices/{id}/readings` | operator | 204 No Content, all the device's readings removed | 400 bad capture, 404 unknown device, 401, 403 (user or device token) |
| `GET /metrics` | none | 200 `application/json` host counters and the `collector` and `sweeper` objects | none |

`HEAD` answers every GET route without a body, and `OPTIONS` is the router's own.

### A reading

```json
{ "time": 1767225600, "sensor": "outdoor-temperature", "value": 21.5 }
```

- `time`: Unix seconds, an unsigned integer other than 0. It is the device's clock; the
  collector does not overwrite it.
- `sensor`: non-empty UTF-8 text of at most 32 bytes, with no control byte.
- `value`: a finite JSON number (a `double`).
- A missing or wrongly typed member and a too-long sensor are refused by the described
  body binding (400, with the RFC 6901 pointer of the member). A value `check()` refuses
  (zero `time`, empty or control-byte `sensor`) is 422 before the handler runs. A sensor
  whose bytes are not UTF-8 is refused as JSON.
- `POST /v1/readings` stores the reading under the device its token names and answers
  202. `POST /v1/readings/batch` takes `application/x-ndjson`: one reading object per
  line, LF or CRLF, a trailing newline optional, no empty lines. It reads the body as it
  arrives through `web::body_reader&` and parses one line at a time, so memory held for
  the upload is one body piece plus `max_batch_line` bytes in the request's arena,
  whatever the batch's size. Lines already accepted stay stored when a later line is
  refused (the response names that line's number, counted from 1); there is no rollback.
  A final line without a newline is accepted. A body read that fails (a reset, a
  timeout, bad framing) is answered by the server with its own status, as for a pulling
  route; the handler stores nothing more and ends.
- A blank line is 400. A line longer than `max_batch_line` is 413 as soon as the limit is
  crossed, before the whole line is read. The response to a batch is sent after the last
  line is parsed and stored.

### List and export

Both take required query parameters `from` and `to` in Unix seconds; the range is
`[from, to)`: `from <= time < to`. `from` equal to `to` is an empty range. Readings come
in ascending `(time, arrival order)`. Both answer 404 for a device id that has never had
a reading stored (a device stays known after its readings are dropped or deleted).

- **List** answers the bounds of the range as one JSON array, built and sent by the
  framework after the handler returns. Memory is proportional to the readings in the
  range; a client that wants a large range without that buffering uses export.
- **Export** streams one reading per line as `application/x-ndjson`, without holding the
  range or the response in memory: the handler walks the store and awaits
  `web::response_writer&::write` for each line, which applies back-pressure like an
  events write and holds at most one response buffer. Status and `Content-Type` are set
  before the first write; the head goes out with the first write, so a 400 or 404 is an
  ordinary response before then. An empty range answers 200 with an empty body at return.
  The export is a snapshot of the readings present when it starts: readings added while
  it streams are not in it, and readings deleted or dropped by retention while it streams
  are skipped. The stream ends when the last reading is written, when the client goes
  (a write answers false), or when the server stops.

### Live feed

An events route at `/v1/devices/{id}/feed`, with a capture and filters. The
`follow_device` filter runs before the head is sent: it registers a subscription at the
store's current sequence for the captured device (the `known_device` filter before it
answered 404 if the device is unknown), so no reading stored after the subscription is
missed between the filter and the handler. Each reading stored for that device becomes
one event:

```
event: reading
id: 42
data: {"time":1767225600,"sensor":"outdoor-temperature","value":21.5}
```

`id` is the reading's announcement sequence at the collector, increasing across all
devices; `data` is the reading as JSON. Only readings stored from the subscription on
are sent (there is no replay of earlier readings). Reads are back-pressured by the
events writer: at most one response buffer is held, and a reader that falls behind slows
its own stream, not the store or the devices. The handler waits for new readings with
`vtr::sync::event` and the events writer's stop token; it ends when the client goes or
the server stops. The subscription's destructor unregisters it when the request ends.

### Deleting

`DELETE /v1/devices/{id}/readings` requires the operator role. It removes every reading
stored for the device and answers 204. The device stays known (a later list answers an
empty array, a later delete answers 204) until a restart; open feeds stay open and go on
receiving new readings. The count removed is added to the `deleted` counter.

### Background sweeper

`sweeper` is a state object given to `run` that is also a service: it has
`run(io::cancel_token)`, `connect(set)`, `metrics_name` and `metrics()`, found by their
shapes with no base class or registration. The framework starts `run` with the server,
stops it with the program's stop token after running requests finish, and logs a failure
that escapes `run`.

- Every `sweep_seconds`, the sweeper reads `ntp::wall_clock::now()`. It acts only on a
  clock whose `quality` is `synchronized` or `past_holdover`; with no time or an `rtc`
  time (not set by NTP) it logs one warning and skips the sweep, and logs when the clock
  is usable again. It does not spin: the next look is the next tick.
- A sweep removes readings whose `time` is before `now - retention_hours` (in seconds,
  from the disciplined clock). The removed readings are grouped by device into a
  summary with the count, minimum, maximum and mean of their values, and one document
  is queued:

  ```json
  { "until": 1767225600,
    "devices": [ { "device": 7, "readings": 12, "min": 18.5, "max": 22.0, "mean": 20.1 } ] }
  ```

  `until` is the sweep's Unix time. No readings dropped means no document and no POST.
- Queued summaries are posted oldest first to `upstream` by an HTTPS POST with a JSON
  body and a 10 s deadline, through `web::client` (kept-open connections, certificate
  checking, the stop token). A 2xx answer removes the summary and counts
  `summaries_sent`; a network, TLS or deadline failure or a non-2xx answer counts
  `summaries_failed`, logs a warning, and stops delivery for this sweep so the next
  attempt is at the next tick, never a spin. The summary stays queued ahead of newer
  ones. The readings are dropped whatever the upstream says; retention does not wait for
  a dead upstream.
- The outbox holds at most 16 summaries. When a new one would exceed that, the oldest is
  dropped, counted in `summaries_dropped` and logged as a warning; a dead upstream
  cannot grow the service without bound.
- Log lines (categories `coll` and `sweep`, at the application's own category ids
  `vtr::log::cat::app_first` and the one after): the sweeper's settings at start, each
  sweep that dropped readings with the count and device count, each summary forwarded, a
  failed forward with how many summaries are still queued, an outbox overflow, and the
  clock unavailable and available again. No token, key or upstream URL is logged.

**A service that fails.** The framework's rule: a service whose `run` throws is logged
and stops the program, unless it catches the failure itself. The sweeper catches upstream
delivery failures as values (the client returns them, and the sweeper counts and logs
them), so a dead upstream does not stop the collector. An unexpected failure escaping
`run` (a bug, or running out of memory where it cannot continue) is not caught: the
framework logs it and stops the program, because a background job that has died
unnoticed is worse than a restart.

### Metrics and health

`/metrics` is the host's route from `web::metrics{}`; the application adds no route for
it. With the services' `metrics_name` and `metrics()`, it holds the host's counters beside
two described objects:

```json
{ "collector": { "devices": 3, "readings": 120, "accepted": 140,
                 "dropped": 20, "deleted": 0, "feeds_open": 1 },
  "sweeper": { "sweeps": 12, "readings_dropped": 20, "summaries_sent": 4,
               "summaries_failed": 1, "summaries_dropped": 0 } }
```

`devices` is devices ever seen since start (kept while empty); `readings` is readings
stored now; `accepted` counts readings stored; `dropped` counts readings the sweeper
removed; `deleted` counts readings the delete route removed; `feeds_open` is live
subscriptions; `sweeps` counts sweep ticks (including skipped clock-unavailable ones);
`summaries_sent`, `summaries_failed` and `summaries_dropped` count delivery results and
outbox overflow.

`GET /health` is 200 `{"status":"ok"}` while the service runs. From the start of a stop
it answers 503 with `Retry-After` ("not ready"), while the framework closes the listener
at once, gives running requests their configured time to finish, cancels the rest, and
then requests the stop token of the services such as the sweeper.

## What the collector asks of the framework

Each row names a need the source has, the proposal section that gives it, and the shape
the source uses. "Must give" is what does not exist in the tree today.

### Host and application

| Need in the source | Proposal item | What the framework must give |
|---|---|---|
| One source with no host header and no `#if` for a host, building as a Linux process, a UEFI image, the twin and later Windows | A1 ("one composition class, with the application in it") and A3 ("`vtr::app` below `web`") | The `vtr::app` header set and namespace below `web`, with the rule checked in `tools/check-deps/rules.json` that it includes nothing from `vtr/http/` or `vtr/web/`; `web::run<api>(...)` over the host type composes the same source on every host. Source includes `vtr/app/...` and `vtr/web/...` only. |
| `app::config<settings>{}` passed to `run`; settings read at start and bound as `const settings&` to handlers and to `connect(set)` | A1, "Settings" | `app::config<T>` reads a described `T` (Linux: JSON file, then environment, then flags, the last given winning; UEFI: a file on the boot volume; twin: from the test), refuses a member with no default that is missing, naming it, and binds the `T` as a `const T&` state object that `connect(set)` reaches with `part<T>()`. The source also asks for `T::check()` to be asked at start (an empty upstream, a zero sweep interval) naming the member; the proposal only says missing required members. |
| `app::secret` for `device_key`, `user_token` and `operator_token` | A1, "Settings" | A described config value holding variable-length secret bytes (`bytes()`), never written to a log, wiped on destruction, usable by `vtr::crypto::hmac::verify` and `crypto::equal`; a required member when it has no default. |
| `app::server_settings server{}` in `settings`, read the same way | A1, "Settings" ("The server's own limits and timeouts are read the same way") | A described type for the HTTP server's limits and timeouts (the fields `http::server_config` has today), defaulted, and a server part that takes it from the bound settings instead of `web_host::server_config()`'s fixed defaults. |
| `readings{}` and `sweeper{}` passed to `run` as state objects; `sweeper` has `run(io::cancel_token)`, `connect(set)`, `metrics_name`, `metrics()`; `readings` has `connect(set)`, `metrics_name`, `metrics()` | A1, "A state object may be a service" | One set class that treats state objects given to `run` as parts: optional `run(io::cancel_token)` started with the server and stopped with it, `connect(set)` called once all parts exist, `metrics_name` and `metrics()` merged into `/metrics`; no base class, no registration, nothing paid by a state object without them. `part<T>()` finds host parts and state objects by type. |
| The failing-service rule | A1, "A state object may be a service" (the proposal's rule; settled by decision 0286) | A service whose `run` throws is logged and stops the program, unless it catches the failure itself. The framework catches a failure escaping `run`, logs it with the service's name and stops the program instead of restarting the job silently. |
| `app::timers` in `sweeper::connect` and `run` | A1, "Host services a handler or service can name" | A named host service with `now()` (`vtr::time::instant`) and `sleep_until(instant, io::cancel_token)` returning success or canceled (the `io::timer_service` shape), built only because `sweeper` names it; the sleep ends when the stop token is requested. |
| `app::logger` in `sweeper`, at application categories `coll` and `sweep` (`vtr::log::cat::app_first` and up) | A1, "Host services a handler or service can name"; A3 ("`event_log`, `live_log`'s feed, the status line" move to app) | The event log as a host service the application can name, with the logger's calls (`info<C, "text">`, `warning`, ...) at categories the application declares; its lines go where the host's event log does (console, `/log`, the display). The `app::event_log{}` option configures the sinks. |
| `app::executor` in `readings::connect`, for `vtr::sync::event` | A1, "Host services a handler or service can name" (not named there yet: the proposal says the application gets what the host's own parts have, and the host's `live_log` already waits this way) | A host service giving the set's `exec::executor&` (or `set.executor()`), so a state object can make a `vtr::sync::event` or `wait_list` for its own waits, like the host's own feed does. Without it the live feed cannot be woken without polling. |
| `app::lifecycle` state in `health`, with `stopping()` | B2, "Stopping cleanly" | A state object, or an equivalent framework call, that says the stop has begun from its start, so `/health` answers 503 at once while the framework closes the listener, drains requests for their configured time and then cancels them, and finally requests the services' stop tokens. |
| `app::ntp("pool.ntp.org")` option and `ntp::wall_clock` found in `sweeper::connect`, with `ntp::time_quality` | A2 ("the clock moves to `ntp`") and A1 ("One NTP part for both native hosts") | `ntp::wall_clock`, `ntp::wall_time`, `ntp::time_quality` in `ntp` instead of `web`, and the one NTP part/option in `app`; the disciplined clock is also a state a service finds with `part<ntp::wall_clock>()` in `connect`. The source passes `app::ntp` to `run` (the proposal's sketch leaves it out, but the sweeper needs the disciplined clock). |
| `web::metrics{}` option and no application route for `/metrics` | A1, "A state object may be a service" (metrics hook) and decision 0116 amendment A1 | `/metrics` served by the framework from `web::metrics{}` and the set's parts, including every service's `metrics_name` described by its `metrics()`, beside the host's counters; the application's route table does not name `/metrics`. `server_metrics` and its `fill_*` functions go. |

### Requests and responses

| Need in the source | Proposal item | What the framework must give |
|---|---|---|
| Filters in groups, chained and nested: `authenticate`, `require_device`, `require_reader`, `require_operator`, `known_device`, `follow_device`; their values bound as handler parameters; a filter binding `{id}` and state; a moved value (`feed_subscription`) whose destructor runs at request end | B2, "Filters"; B1, "Events routes can refuse" | `web::filter<F>` as a group item: `F` has a handler's binding rules (state, captures, fields, queries), its success value is bound by the routes under it as `const T&` (and lives to the end of the request, destructor included; move-only allowed), its outcome is the response with the request body never read, it may be a coroutine, and a handler that takes the filter's value outside such a group does not compile. A group without filters has no code for them. Filters on an events route run before its head is sent; decision 0117's early head stays for `EventSource`. |
| `web::field<"authorization">` in `authenticate` | B2, "Parameters" | Request field binding with `value` and `present` like `web::query`'s, for a named field, optional unless `required_field`; the header name compared without case. Existing `web::required_query<"from", std::uint64_t>` and capture binding in filters are used unchanged. |
| `web::body_reader&` in `batch` | B1, "One rule for bodies"; B2, "Parameters" (multipart on it later) | **Landed in 12i batch 1:** `web::body_reader&` (`vtr/web/request_body.hpp`) gives `co_await body.read()` the next borrowed piece, an empty piece at the end, or a value error, and `web::body_bytes` gives the whole body; a handler gets a body only through a parameter that asks for one, and the raw `rq.body` is empty in every table. Still to give: multipart binding on `body_reader&` (B2). |
| Described JSON body `reading posted` with `reading::check()` | B2, "Errors in one form" (and the existing `web-json` binding) | The described body binding stays as it is (`application/json` or `+json`; 415, 413, 400 with pointer, 422 from `check()`), with `check()` returning the one `web::problem` type used for outcome bodies too. |
| `web::unauthorized_t<"Bearer">` in `authenticate`'s result and `web::unauthorized<"Bearer">()` | B1, "A valid 401" | **Landed in 12i batch 1:** a 401 outcome type carrying its `WWW-Authenticate` challenge at compile time (`web::unauthorized_t<"Bearer">`, returned by `web::unauthorized<"Bearer">()`), the bare form removed, and the standard reason phrase for every status the framework answers (`http::reason_phrase` covers the 406, 409, 415, 422 and 507 the router answers too). |
| `web::problem` and `web::problem_errors{}` in `run` | B2, "Errors in one form" | RFC 9457 `web::problem` (status, title, detail, pointer, owned text for a detail built at run time) as a handler outcome; `web::result`'s alternatives may be any type with a status and a body, not only `status_of` tags; `web::problem_errors{}` makes every framework refusal (bad capture/query, 404, 405, 406, 413, 415, 500) a problem so every error has one form. |
| `web::result<web::no_content_t, web::problem>` in `batch` and `export` | B2, "Results" and "Errors in one form" | A `web::result` whose success is a bare status (`web::no_content_t`, 204) and whose error is a `web::problem`: the status success is written as that status with no body, not as a body value. |
| `web::accepted_t add(...)` and `web::no_content_t` | B2, "Results" (`web::accepted`) | `web::accepted_t` and `web::accepted()` answering 202 with no body, beside the existing `web::no_content()`. |
| `web::response_writer&` in `export_readings` | B2, "Streamed responses" | A handler parameter that streams a response: `set_status`/`set_content_type` before the first write, `co_await out.write(bytes)` with an events-like back-pressure and false when the client is gone or the server stops; the head goes on the first write, so an error outcome before it is an ordinary response; a success with no write sends the head with 200 and the set fields at return; a successful result after writes ends a 200 stream, while a non-success result after the head is a handler failure (the stream is reset). |
| Events route `web::events<"/feed", feed>` under `/v1/devices/{id}`, with filters and a capture | B1, "Events routes can refuse" and "events routes gain captures"; decision 0117 as amended | An events route takes the request the router's matcher selects for it as a GET route with the same pattern (escapes, capture binding, the 405/Allow choice); captures are bound by the route's filters and handler as any route binds them; filters refuse before the head is sent; the early head before the handler stays for an accepted stream (`text/event-stream`, `Cache-Control: no-cache`). |
| `web::client` in `deliver` | B2, "An outgoing client" | A host service (built when a service names it) that POSTs a described JSON body to an HTTPS URL, with fields, a per-request deadline and stop token, kept-open connections and certificate checking; network, TLS, deadline and HTTP failures come back as values so the sweeper can count and retry, never as a throw; trusted roots for an image are the framework's decision of its own. |

The live feed's wait (`vtr::sync::event` in `readings`, awaited with `events.stop()`) and
the sweeper's clock arithmetic use libraries already in the tree (`sync`, `crypto`,
`json`, `time`); the rows above are the framework pieces the source asks for.

## Not built

There is no `CMakeLists.txt` here and no target in the root build: `collector.cpp` is the
target the framework must make compile unchanged. The source is kept under the tree's
source lint and document rules; when the framework lands, this becomes an
`examples/collector/` application built through `vtr_app` on each host, with a simulated
twin whose tests set `settings` directly, drive each route and role and failure, and run
the sweeper against a virtual clock and an HTTPS upstream stub.
