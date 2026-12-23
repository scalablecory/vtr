# Proposal: a host layer under `web`

- Status: proposed; nothing here is built or scheduled
- Date: 2026-12-23
- Author: Claude, at the owner's request
- Measured at: `57390cc0f` (`origin/main`)
- Would amend: decisions 0104 (host options), 0108 (items 8 to 12, the NTP clock) and
  0116 (amendment A1, the host view and metrics)
- Would touch: `platforms/web-host/`, `libraries/net/web/`, `libraries/net/web-json/`,
  `libraries/net/ntp/`, `examples/hello-web/`, `examples/web-app/`

## The question

The owner, 2026-12-23: many libraries use the `web` namespace to integrate into the web
framework. Is that scaling, and are these really web integration points, or is more and
more being put in `web` that should not be there?

## Answer

About half of what an application asks for through `web::` has nothing to do with HTTP.
The protocol libraries are clean: `ntp`, `mdns`, `dhcp6`, `linklocal`, `log` and
`stability` do not know `web` exists. The names are added in `platforms/web-host/`, and in
`libraries/net/web/` for the clock.

The misplaced names are the visible part. The larger cost is that each host connects the
options to each other by hand, and there are three hosts.

This proposes three steps, each useful alone, in this order:

1. **One composition class for every host.** Parts connect themselves; no host names an
   option.
2. **The clock moves to `ntp`.** `web` stops depending on `ntp` and `timebase`.
3. **A `vtr::app` layer below `web`** holds the options and services that are not web.

If only one is done, it should be step 1.

## What is there today

### The options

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

`web::wall_clock` is not an option, but it is the clearest case. It is a clock disciplined
by NTP, with leap seconds, holdover and seeding from an RTC. Only two members serve HTTP:
`unix_time()` for Date and `next_poll_s()` for `Retry-After`. It is why
`libraries/net/web/CMakeLists.txt` lists `ntp` and `timebase`.

One visible effect: `tools/readme_image_parts.json` counts `vtr::web_host` under "The web
framework", so the size table charges NTP, mDNS and log glue to it.

### The common code

Most of `platforms/web-host/common/` that serves these options does not reach HTTP. By
following includes, none of these headers includes `vtr/http/` or `vtr/http2/`:

- `ntp_service`, `clock_stability`, `rtc_seed`
- `native_mdns`, `mdns_reports`, `native_ipv6`, `native_link_local`
- `lease_resolver`, `listed_resolver`, `reported_resolver`
- `status_line`, `address_line`, `memory_gauges`, `hook_signal`, `arena_pages`

Two do, for small reasons:

- `event_log.hpp` includes `vtr/http/server.hpp` for `http::request_head`, in the three
  functions that log a request.
- `bulk.hpp` includes it for `http::spawn_started`, a helper with nothing HTTP about it.

### The wiring

An option has a part in each host, `option_part<Option, Context>` (decision 0104 item 3).
That works well for what a part does alone. What it lacks is a way for parts to find each
other, so each host's root does it:

| Root | Code lines | How it connects parts |
|---|---|---|
| sim, `vtr/web/app.hpp` | 336 | 11 `if constexpr` branches on options |
| UEFI, `uefi_services.hpp` | 277 | 15 such branches, most of them the same ones |
| Linux, `vtr/web/app.hpp` | 404 | no `option_part`; see below |

The Linux host never took decision 0104's model:

- `run` has a list of the option types it accepts, repeated in its error message.
- `run_with` takes `bool V6, bool Mdns, bool Services`; other templates take
  `bool Stable`, `Live`, `Named`, `H2` and `H3`.
- Most options have a `no_*_part` class for their absence.

Consequences:

- **An option is a wide change.** Files under `platforms/web-host/` in the main commit
  that added each: `ntp` 13, `live_log` 13, `connection_limit` 13, `link_local` 11,
  `metrics` 11. `h3` took 10 for the simulated and Linux hosts, then more commits for UEFI
  and for its metrics.
- **The twin is not the image's composition.** `.claude/rules/compositions.md` says an
  image and its twin share one composition class. Here they are two, `sim_host::bundle`
  and `uefi_host::option_services`, so a wiring mistake in one is not seen by the other.
  About half of the simulated NTP part (53 of 116 code lines) is also in the UEFI one.
- **Closed lists.** `host_view` has one hook per feature. `server_metrics` names every
  source, so a part with counters needs a struct, a `fill_*` function and an edit in each
  host.

`list_pools`, added on 2026-12-22, already does it the other way: each part adds its pools
to a registry, and the root names none. Step 1 extends that to the rest.

### What works, and should stay

- **The application's side.** `web::run<api>(store{}, web::https{}, ...)` is short, takes
  options in any order and refuses a bad set at compile time.
- **Pay-for-use.** Footprint gates hold an application without an option to none of its
  code.
- **Hyper-V.** It reused the UEFI host by replacing its machine and NIC (decision 0208),
  and did not become a fourth root.

## Pressure from the plan

More options are planned:

| Item | Milestone | Adds |
|---|---|---|
| Encrypted DNS (11d) | M7 | DNS over TLS, HTTPS and QUIC, "each transport is an argument to `web::run`" |
| ACME (12b) | M18 | an option beside `web::https`, and certificate events other parts subscribe to |
| OTLP and Aspire (12b) | M18 | endpoints and exporters, as `web::run`'s options |
| Several interfaces (12c) | M18 | NIC selection, as the host's options |

ACME's events and the DNS transports are both parts that other parts must find, which is
what the roots do by hand.

## Proposal

### Step 1: one composition class, and parts that connect themselves

Names do not change in this step, and neither does `hello.cpp`.

**1.1 One set class.** One template replaces `bundle`, `option_services` and `run_with`.
What differs between hosts goes in a host type it takes as a parameter: socket and
listener types, keys from entropy, the DNS servers now, the time at boot, where the ready
line goes, and how the program starts and stops.

**1.2 Parts connect themselves.** Once every part is built, the set calls `connect(set)`
on each part that has it. A part looks up what it needs:

```cpp
// In the HTTPS part: its certificate follows the name mDNS answers for.
template <class Set>
void connect(Set& set) {
  if constexpr (Set::template has<mdns>)
    set.template part<mdns>().watch_names(&option_part::named, this);
}
```

The rule about a pair of options is then written once, in the part that cares. Today it is
written in each root. The existing optional members stay as they are: `run`,
`report_to`, `list_pools`, `address_changed`, `link_changed`, `ipv6_changed`.

**1.3 Options state their requirements.** `web::h2` says it needs `web::https`,
`web::stability` that it needs `web::ntp`, `web::live_log` that it needs
`web::event_log`. One check in the set replaces the assertions in each host.

**1.4 Parts own their metrics.** A part gives a name and a described value:

```cpp
static constexpr std::string_view metrics_name = "mdns";
[[nodiscard]] mdns_metrics metrics() const noexcept;
```

The set writes `/metrics` from the parts that have them, through one type-erased hook.
`server_metrics` and the `fill_*` functions go. A part may report more than one object:
HTTPS has `tls` and `h3`.

**1.5 One NTP part for both native hosts**, over the host type, as `native_mdns` and
`native_ipv6` already are. Linux keeps its own mDNS and test-services parts, since there
the OS owns the network, but they join the same set.

### Step 2: the clock moves to `ntp`

| Now | Then |
|---|---|
| `web::wall_clock`, `wall_time`, `time_quality` | `ntp::wall_clock`, `ntp::wall_time`, `ntp::time_quality` |
| `web::time_status`, `time_source`, `replaced_time_source` | `ntp::service_status` and its parts |
| `time_page.hpp` in `web`, `time_json.hpp` in `web-json` | `platforms/web-host/`, beside `stability_json` and `metrics_json` |

`web` keeps the `date_source` concept. It is matched by shape (`unix_time()`), so the
router needs no NTP type, and `web` drops `ntp` and `timebase` from its dependencies.

`ntp` is header-only today and `wall_clock` has a source file, so `ntp` either becomes a
compiled library or takes the clock inline. A new component is the alternative. I prefer
`ntp`: the clock is a thin layer over its `steered_clock` and snapshots.

### Step 3: `vtr::app` below `web`

A new header set, platforms/app-host/, with namespace `vtr::app`:

| Goes to `app` | Stays in `web` |
|---|---|
| the option mechanism and the set class | `run`, routes, results, handlers |
| `ntp`, `stability`, `mdns`, `ipv6`, `link_local` | `https`, `h2`, `h3`, Alt-Svc |
| `event_log`, `live_log`'s feed, the status line | request lines, `log_stream` |
| `test_services` | `connection_limit` |
| the metrics hook, stack and pool gauges | `metrics_json`, HTTP and router counters |
| the machines (UEFI, Hyper-V, Linux, simulated) | the web server, as one part of the set |

The application then reads:

```cpp
return web::run<api>(
  store{},
  web::https{}, web::h2{}, web::h3{},
  app::ntp("pool.ntp.org"), app::mdns("vtr"), app::ipv6{},
  app::event_log{}, app::live_log{}, web::metrics{});
```

**The test for where a name goes:** would a program with no HTTP server want it? If so it
is `app`. **The rule:** `app-host` includes nothing from `vtr/http/` or `vtr/web/`. It
needs a check; `tools/check-deps/rules.json` names neither header set today.

**Hard parts:**

- *The event log.* Its core logs any source; the three request functions move to `web`,
  which adds its lines to the same log. The status line's request count becomes a value a
  part supplies.
- *`bulk.hpp`.* `http::spawn_started` moves down to `async-io` or `executor`.

**The name.** `app` matches `vtr_app()` and `vtr::platform::app_main()`, and the tree uses
`vtr::app` only as a string in a tool's test. `host` reads well but already means the
hypervisor in the Hyper-V code, the DHCP client's interface and the mDNS label.

**What this does not fix.** Inside `vtr::app`, `ntp` and `mdns` still hide the libraries
of the same name, so code there still writes `vtr::ntp::`. That is confined to the host
code.

**Not proposed: `app::run`.** `web::run` stays the only entry until a program without a
web server needs one. Step 3 makes one possible; designing it now would be guessing.

## Alternatives

- **Do nothing.** Nothing is broken. M7's transports and each later option pay the wiring
  cost again, and the twin keeps testing its own wiring.
- **Rename only (step 3 without step 1).** Fixes how it reads. Costs most of the edits and
  leaves the wiring as it is.
- **Step 1 only.** Most of the gain with no API change. `web` still holds names that are
  not web. A sound place to stop.
- **Move the services into `libraries/`.** Several would qualify, being portable. It would
  make each a component with its own gates, before anything but these hosts uses them.
  Step 3 does not prevent it later.
- **Run-time registration of parts.** Simpler to write, but it links what it registers
  and costs indirect calls, against the pay-for-use rule.

## Cost and risk

**Size of the renames.** Uses of the `web::` names that would move, comments included:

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

- **Footprint gates can pass for the wrong reason.** `--forbid "wall_clock"`,
  `"ntp_service"` and `"web_host::self_signed"` match symbol names. After a rename they
  match nothing and still pass. Every renamed symbol's `--forbid` changes in the same
  commit, and each is shown to fail once on an image that has the feature.
- **Mutation specs quote source text.** `examples/hello-web/tests/mutations.json` and
  `libraries/net/web/tests/mutations.json` need the same edits.
- **Image size.** Step 1 should not change it, but one set class may inline differently.
  Take `footprint.py` numbers before and after for `hello_web` and `hello_minimal`.
- **`/metrics` member order** may change. The dashboard reads members by name.
- **Conflicts.** The Linux lead's M5 batches are changing these files now.

## When

- **Not during M5.** It has open items in the web hosts, and this would conflict with
  each.
- **Before M7.** Encrypted DNS adds up to three options, and would be the first to
  benefit.
- **Step 1 before M6's numbers are recorded,** if it goes in M6, so they are not taken
  twice.
- Steps 2 and 3 can follow at any time. The longer step 3 waits, the more there is to
  rename.

## How it would be accepted

- **Step 1:** no root names an option other than the server's own. The simulated and UEFI
  hosts instantiate the same set class. Existing hello-web and web-app tests pass
  unchanged, apart from tests that name the replaced types. Images are no larger, or the
  difference is explained.
- **Step 2:** `web` builds without `ntp` and `timebase`.
- **Step 3:** a check fails when `app-host` includes `vtr/http/` or `vtr/web/`, and each
  changed `--forbid` was seen to fail.
- **All:** a trial option, added on every host and then dropped, touches only its own
  files.

## What was checked, and what was not

- Counts come from the tree at the commit above. "Code lines" drop comments and very short
  lines, so treat them as approximate. "Same lines" are exact matches in order.
- **Part-owned metrics (1.4) were probed.** A program over the real `json` library wrote
  the same document from a closed struct and from parts through a type-erased hook: the
  bytes matched with a source present and absent, on GCC 14 and Clang 20. It covered two
  small sources and no image size.
- **The set class and `connect` (1.1, 1.2) were not prototyped.** They follow patterns the
  hosts already use, but Linux is the uncertain one: its server is built before the ring
  and closed after it, and options such as `ipv6` choose types early.
- Nothing was built or measured for size.

## Questions for the owner

1. **What do you picture running on this besides a web server?** The planned audio, color
   and GPSDO showcases may each have a web page, or may not. If one has none, step 3 has a
   second user and `app::run` should be designed with it. If they all do, step 3 is about
   clarity alone, and stopping after step 1 or 2 is reasonable.
2. **Where should it go in the plan?** The recommendation is step 1 at the start of M6,
   and the rest before M7.
