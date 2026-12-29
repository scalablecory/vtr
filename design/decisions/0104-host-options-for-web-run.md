# 0104: Host options for `web::run`: typed arguments, a part per host, summed limits

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-17)
- Date: 2026-12-14
- Phase: 12d
- Governs: `platforms/web-host/`, `examples/web-app/`, `examples/hello-web/`,
  `cmake/vtr-app.cmake`, `tests/hello-minimal/`

## Context
Decision 0103 let an application ask for HTTPS with a `web::https` argument, as `run`'s
first argument, through one more `run` overload per host. Two more host services were
waiting: mDNS and the bulk test services (discard, chargen), both until now hand-written
in `examples/web-app/uefi.cpp`'s service set. An overload per option and per combination
does not scale (three options make eight overloads per host), and 0103's overloads needed a
`requires` clause on each plain `run` so its `State&&...` pack did not bind the option by
rvalue reference and win (`.claude/rules/code.md`). The UEFI host's stack also had fixed
limits (48 connections under HTTPS, otherwise the defaults), so a new service's sockets
could fail to bind, which the host turns into a panic.

Forces:
- Pay-for-use: an application without an option links none of its code (footprint gates).
- The application file names no host type; an option means the same on every host.
- One `run` per host, whatever the options.
- An option's sockets always bind: the stack is sized for what the application asked.
- The name mDNS answers for must be one the HTTPS certificate covers, or clients that find
  the host by name cannot verify it.

## Alternatives
- **An overload per option set**: what 0103 started. Eight overloads per host for three
  options, each with its exclusion clause.
- **A config struct with a field per option** (`std::optional<https>`, `bool mdns`): a
  runtime choice, so every image links every option's code; rejected by 0103 for HTTPS.
- **Template flags** (`web::run<Api, web::with_mdns>`): no place for an option's values
  (the credentials, the host name) but the host's own configuration.
- **Typed arguments recognized by a concept** (chosen): `web::run<Api>(options...,
  state...)`, in any order, each option a type that says what it needs.

## Decision
- **1. An option is a type**: `web::host_option<T>` holds when `T` has a static
  `web_host::option_needs needs` (`<vtr/web_host/options.hpp>`). `web::https`,
  `web::mdns` and `web::test_services` are the options; every other argument of `run` is
  application state. (Amended by decision 0284: `mdns` and `test_services` move to
  `vtr::app`; `https` stays in `web`.)
- **2. One `run` per host**: `run<Api>(Args&&... args)` splits `args` into the options and
  the state by the concept (`web_host::split_options`), in any order and anywhere among the
  state; each option type at most once (a static assertion). This amends 0103 item 1:
  `web::https` need not be first, and no host has an HTTPS overload.
- **3. A part per option per host**: each host defines `option_part<Option, Context>` for
  the options it serves, in `<vtr/web_host/host_https.hpp>`, `host_mdns.hpp` and
  `host_test_services.hpp`, which the application's `<vtr/web/https.hpp>`,
  `<vtr/web/mdns.hpp>` and `<vtr/web/test_services.hpp>` include. A part is built from a
  context that holds every option of the set, so one option can read another's (mDNS
  advertises the HTTPS port). A host without a part for an option refuses it at compile
  time (the Linux host serves `https` alone). (Amended by decision 0284: one set class
  over a host type replaces the per-host wiring; parts connect themselves with
  `connect(set)` and one check in the set replaces the hosts' assertions.)
- **4. Summed limits**: on a host with the native stack, the stack's tables are the host's
  default plus every option's `needs` (connections, listeners, UDP sockets), computed at
  compile time. `https` adds 16 connections and a listener (its backlogs and refusals);
  `mdns` a UDP socket; `test_services` two listeners and `2 * bulk_sessions + 2`
  connections, a reserve of their own beside the HTTP budget.
- **5. mDNS**: `web::mdns("vtr")` takes the host label, checked at compile time
  (`mdns::valid_hostname`, a `consteval` constructor). The host answers for
  `<label>.local`, advertises `_http._tcp` (and `_https._tcp`) with DNS-SD, re-probes after
  a carrier change, and prints the ready line once the name is announced. With `https`
  the host checks at start that the leaf's subjectAltName covers `<label>.local`
  (`web_host::require_leaf_covers`) and panics otherwise.
- **6. A handler beyond a route table**: the UEFI host's set (`uefi_host::option_services
  <App, Nic, Options...>`) takes the application as a type; `web::run` gives it
  `route_app<Api, State...>`, and a composition with its own handler gives its own
  (`examples/web-app/uefi.cpp`: the routes behind `front`, `/stats`, the dump), which reads
  the parts' counters through the set and may name the set's frame source. (Amended by
  decision 0284: one set class over a host type replaces `option_services`, `bundle` and
  `run_with`; state objects may be services with `run`, `connect` and metrics, and host
  services are built only when named.)

## Consequences
- An application asks for mDNS the way it asks for HTTPS: `hello_web_mdns` is hello.cpp
  plus `web::mdns("vtr")`. The footprint gates `hello_web_footprint_no_tls`, `_no_mdns`
  and `_no_test_services` hold an application without an option to none of its code.
- web-app's UEFI images keep only their own part: the routes, the counters, the dump and
  the NIC's counters; mDNS, the test services, HTTPS and the ready line are the host's.
- The UEFI test images' stack has six more connection slots than before (the test
  services' reserve): about 0.9 MB more `.bss` in `web_app_uefi_test` (128 KiB receive
  buffers each).
- The Linux host has no mDNS or test-services part: an application that asks for them is
  built for UEFI and the twin only (`vtr_app(... HOSTS sim uefi)`). Since 2026-12-16 it
  has both (decision 0108 item 30): the interface is the host's (`--interface IF`), so
  no option takes a runtime value.
- Revisit if an option needs a runtime value the application file cannot give (the Linux
  host's interface for mDNS), or if two options must share a resource the context cannot
  express.

## Evidence
- 2026-12-14: `hello_web_mdns_twin` (vtr.local by a legacy unicast query, link faults) and
  `hello_web_mdns_qemu`; web-app's UEFI tests (`m1_uefi`, `_shipped`, `_idle`,
  `m1_uefi_https`, `_shipped`, the Intel NICs') pass unchanged on the host's parts. Sizes
  are in the plan item (12d, "mDNS and the discard, chargen and bulk services").

## Amendments

- **A1. One set class over a host type (decision 0284, item 1, 2, 3 and 8).** The per-host
  wiring of items 1, 3 and 6 is amended: one set class over a host type (sockets,
  listeners, entropy, DNS servers, the boot time, the ready line, start and stop) replaces
  `bundle`, `option_services` and `run_with`; parts connect themselves with
  `connect(set)`, options state their requirements and one check in the set replaces each
  host's assertions; a state object given to `run` may be a service with optional `run`,
  `connect`, `metrics_name` and `metrics()`, and host services are built only when named;
  settings are read by `app::config<T>`. `web::mdns`, `web::test_services` and
  `web::event_log` move to `vtr::app`; `web::https`, `web::h2` and `web::h3` stay in
  `web`. See decision 0284.
