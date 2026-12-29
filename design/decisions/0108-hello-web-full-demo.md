# 0108: The hello-web showcase: JSON, NTP time, every HTTP version, the event log, IPv6

- Status: accepted (the owner, 2026-12-14, with the amendments below and the four
  recommendations of "Open questions")
- Date: 2026-12-14
- Phase: 12g
- Governs: `examples/hello-web/`, `tests/hello-minimal/`, `platforms/web-host/`, `libraries/net/web/`,
  `libraries/formats/json/`, `libraries/net/web-json/`,
  `libraries/net/ntp/`, `libraries/net/dns/`, `libraries/net/http/`, `libraries/net/http2/`,
  `libraries/net/http3/`, `libraries/security/x509/`, `hal/uefi/`,
  `cmake/vtr-app.cmake`, `libraries/media/text-grid/`, `tools/font/`,
  `libraries/core/log/`, `hal/linux/log-linux/`, `hal/x86_64/`, `hal/aarch64/`,
  `platforms/x86_64-uefi/`, `platforms/aarch64-uefi/`,
  `platforms/uefi-common/src/display.cpp`, `platforms/uefi-common/demo/display_demo.cpp`,
  `tools/test-runner/`

## Context
The owner's priority (2026-12-14, `plan/rules.md` "Priority") is the hello-web showcase,
phase 12g: one `hello.cpp` of about 60 lines that serves JSON in and out, time from NTP,
HTTP/1.1, HTTP/2 and HTTP/3 from one route table under a certificate made at boot, a
color-coded event log on the console and the display, IPv6 and mDNS (parts (a) to (f) of
12g's "hello-web, the full demo"). Each part is an argument to `web::run`, as `web::https`
and `web::mdns` are (decision 0104), so an application that asks for none of it pays
nothing, and each part lands in hello.cpp as soon as what it needs exists.

What exists (2026-12-14): the router and its version-neutral types (`http::request`,
`http::response`; `http2::response` derives from the latter), coroutine handlers (0102),
HTTPS on the host with HTTP/1.1 only (0103), host options (0104), the error page (0105);
`ntp`'s full client (engine, filter, selection, Kalman discipline, `steered_clock`;
decision 0056); `dns`'s resolver and `connector<Resolver, ...>`; `crypto`'s P-256 key
generation and ECDSA signing; `tls`'s server ALPN (`server_config::alpn`); `x509`'s
reader (no writer); `http2`'s server on the buffered handler kind only; `quic` with
HTTP/0.9; `dhcp6`, the native stack's IPv6 and `mdns`'s dual-stack responder; `telemetry`
(counters, not events). Missing: `json`, HTTP/3 and QPACK, a log library, a display.

Forces: strict pay-for-use with a footprint gate per part; freestanding (no heap on the
request path, no hosted init); errors per decision 0096 (peer input stays a value);
failures are not timeouts; secrets from entropy; three hosts (UEFI native stack, Linux
io_uring, the twin) for every part; libraries never depend on `platforms/` or on `log`.

## Alternatives

**(a) How a type maps to JSON** (C++23 has no reflection):
- *A constexpr list of names and member pointers*, a static member beside the members:
  `static constexpr auto json = json::fields("id", &item::id, "name", &item::name);`.
  Names are free text (camelCase on the wire, snake_case in C++), types come from the
  pointers, a wrong pointer is a compile error, and the list is plain constant data the
  reader and writer walk with a fold. Costs: each name written twice.
- *Aggregate decomposition plus a list of names*: structured bindings give the members
  by position, the names come in a parallel list. Counting members needs brace-init
  probing (fails on arrays and bases, slow to compile), and a member inserted or
  reordered silently pairs a value with the wrong name when the types agree. Rejected.
- *A macro* (`VTR_JSON(item, id, name)`): no repetition, but wire names equal C++ names,
  diagnostics point into the expansion, and the tree has no macro-based API to match.
  Rejected.

**(a) Where the binding lives**: in `web` (rejected: `json`'s descriptions are useful
without HTTP, and `web` would link a JSON reader for every table); in `json` alone
(rejected: 415, 413 and the response lease are HTTP's); split, chosen: descriptions and
typed read and write in `json`, the HTTP mapping in an adapter target of `web`.

**(b) Who owns the NTP loop**: the application's own coroutine handler (rejected: every
application repeats the loop, and a handler's life is a request's); a library service in
`ntp` that also serves time to handlers (rejected: `ntp` would name `web`'s state
types); the host, as a host option, chosen: as `mdns` is.

**(b) SNTP `run_named` against the full client**: SNTP takes one address and has no
selection, so a falseticker among a pool's addresses wins; the full client polls up to
`N` at once with intersection and clustering. The full client, chosen.

**(c) Making HTTP/2 an option**: a field of `web::https` (`.h2`, the 12d note): changes
`https`'s type per combination and puts two parts in one; separate options `web::h2{}`
and `web::h3{}`, chosen: each its own `needs`, its own part and its own gate (0104's
machinery unchanged). Names `http2`/`http3` are refused because `web::http2` would hide
the namespace `vtr::http2` inside `vtr::web`.

**(c) The certificate's addresses**: no IP SANs (rejected: curl to the address fails the
name check unless pinned); reissue on each address change with the key fixed for the
boot, chosen: the key, and so the public-key pin, stays the same; only the certificate
fingerprint changes.

**(d) How logging reaches a slow sink**: a synchronous `noexcept` write at the call site
(rejected: a serial line of 80 characters at 115,200 baud is about 7 ms, so a request
logs at the speed of the UART on the single core); a heap queue (rejected: freestanding);
a bounded per-core ring drained by a task, chosen: the call copies a record and returns,
a full ring drops and counts.

**(d) Compile-time filtering**: a macro that discards its arguments unevaluated
(rejected, as in (a)); a function template whose level and category are template
arguments and whose body is `if constexpr`, chosen: a disabled call compiles to nothing
when its arguments have no side effects (a known hazard below).

**(d) How the libraries' events reach the log**: a `log` dependency in `dns`, `http`,
`tls`, `ntp` (rejected by the item: libraries stay free of `log`); observers in each
library (rejected where the host already sees the event); the host's own seams, chosen,
with one library hook where none exists (item 20).

**(d) The font**: an existing permissive bitmap font (Spleen, Terminus, the VGA ROM font:
third-party data, and the ROM font's terms are unclear); vector strokes rasterized by a
script (more code than the glyphs); glyphs drawn in-tree as text bitmaps, chosen.

**(d) Scrolling a linear framebuffer**: moving pixel rows reads back framebuffer memory,
which is uncached or write-combined on hardware (slow reads); a ring of row offsets
needs a display that can scan from an offset, which GOP's linear buffer cannot; a cell
shadow in RAM repainted write-only, chosen.

**(e) IPv6 always on in the hosts** against an option: always on gives every route
table the address table, neighbor cache, NDP, DHCPv6 and second listeners; `web::ipv6{}`
as an option, chosen.

## Decision

### (a) JSON in and out
- **1. Descriptions**: a type is described by
  `static constexpr auto json = vtr::json::fields("name", &T::member, ...)` or, for a type
  the application cannot edit, a `json_fields(vtr::json::type_t<T>)` found by
  argument-dependent lookup; `json::described<T>` detects either. Member types: integers
  (each width, signed and unsigned), `double`, `bool`, `std::string_view`,
  `json::bounded<char, N>`, `std::optional<M>`, described types, `std::span<const M>` and
  `std::array<M, N>` out, `json::bounded<M, N>` in and out. `fields(...)` takes an
  optional last argument `json::refuse_unknown` (the default ignores unknown members).
- **2. Where it lives**: `json` (12d) holds the reader, the writer, `fields`, `bounded`
  (a fixed-capacity array with a count, `span()` and `view()` for `char`) and
  `json::read<T>(text, arena) -> json::read_result<T>` and `json::write(writer, value)`.
  `json` names no HTTP type. `web`'s adapter target `vtr::web-json`
  (`<vtr/web/json.hpp>`) holds the HTTP mapping; a table without it links no JSON code.
  It does not wait for 13i's `pmr` (the owner, 2026-12-14): every allocation is the
  request's arena.
- **3. Results**: a handler returning a described `T` (or `std::span<const T>`, or
  `web::result<T, ...>` holding one) answers 200 `application/json`; `web::created<T>`
  answers 201, with `Location` when given one. The writer writes straight into the
  response's lease; a body larger than the response buffer is 500, as text is today.
  Accept is not negotiated for JSON unless the route has an `accepts` predicate.
- **4. Parameters**: a parameter of a described type `T` (by value or `const T&`) is read
  from the body. At most one per handler, and only on POST, PUT and PATCH routes: both
  compile errors. Strings without escapes borrow the request buffer; unescaped ones and
  nothing else go into the arena (decision 0100).
- **5. Refusals, all values** (decision 0096 item 4: a peer sends them): no
  `Content-Type`, or one that is not `application/json` or `*/*+json`, or a `charset`
  other than `utf-8`: 415. A body over the route's limit (`web::json_limit<N>` on the
  route, default the server's `max_body`) or an arena too full to hold the decoded
  strings: 413. Not JSON, invalid UTF-8, a duplicate member name, a missing required
  member, `null` for a non-optional member, a wrong type, an unknown member under
  `refuse_unknown`, an integer out of its type's range or with a fraction, an array over
  `N`, nesting over the reader's `max_depth`: 400. A 400 names the first bad member as an
  RFC 6901 JSON Pointer in an RFC 9457 body (`application/problem+json`: `title`,
  `status`, `detail`, and the extension member `pointer`), written by the same writer. The
  arena is rewound to its mark on every refusal (as `web`'s bindings are today).
- **6. Numbers**: `json` formats doubles as the shortest text that reads back to the same
  value and reads them correctly rounded, in-tree and freestanding (libstdc++'s
  floating `to_chars` is not in an image); integers are exact to 64 bits; NaN and
  infinities are refused on write (a 500: the application's bug) and do not exist on read.
- **7. Optional members**: `std::nullopt` is omitted on write; absent or `null` reads as
  `std::nullopt`.

### (b) Time from NTP

Amended by decision 0284 item 7: `wall_clock`, `wall_time`, `time_quality` and the
service-status types move to `ntp::`, the time pages to `platforms/web-host/`, and `web`
keeps only the `date_source` concept. The items below describe the clock as it stood in
`web`.

- **8. The option**: `web::ntp("pool.ntp.org")` (`<vtr/web/ntp.hpp>`) takes a server name,
  checked at compile time (a `consteval` constructor, as `web::mdns`), and optional
  fields `.servers` (addresses to poll, at most `N`, default 4) and `.holdover_s`. Its
  `needs` add one UDP socket. All three hosts serve it.
- **9. The service**: the host runs `ntp::full_client` (decision 0056) on one UDP socket
  over the host's timers, with `steered_clock` over the host's raw monotonic clock
  (the executor's timer clock) and the leap table compiled into `timebase`. It resolves
  the name through the host's resolver (A, and AAAA under `web::ipv6`), adds up to
  `.servers` addresses, and resolves again when the answer's TTL ends, when an
  association ends (DENY, RSTR) or when one has been unreachable for the engine's
  `unreach_polls`; a replacement is an address not already polled. A failed lookup
  suspends with doubling backoff (64 s to 1,024 s), never retries at once. Polling,
  bursts at start, KoD RATE, steps (at most three at start, then only after 900 s of
  persistent offset) and slews are the engine's. The service never sets a system clock:
  on Linux too it disciplines its own clock, beside the realtime clock.
- **10. `web::wall_clock`**: a class (`<vtr/web/wall_clock.hpp>`, in `web`) a handler
  takes by reference as state. `now()` returns `std::optional<web::wall_time>`: Unix
  time in nanoseconds, the last adjustment's offset, the time since the last accepted
  sample, the stratum and leap indicator. It is `std::nullopt` before the first
  adjustment and again after `.holdover_s` (default 86,400) with no accepted sample. It
  reads the raw clock through one function pointer the host sets, so it is one type on
  every host. The existing concept named `web::wall_clock` (the Date source) is renamed
  `web::date_source`, and a source returning `std::optional` is allowed: no Date field is
  sent while it is empty (RFC 9110 6.6.1). With `web::ntp`, the NTP clock is the Date
  source on every host; without it the Linux host keeps the realtime clock and the others
  send no Date, as today.
- **11. Before synchronization**: a handler answers `web::unavailable(retry_after_s)`, a
  503 with `Retry-After` in seconds; hello.cpp passes the service's `next_poll_s()`
  (at least 1).
- **12. Cores**: the clock is read on the core that runs the service; a multicore host
  gives each other core a copy posted after each adjustment (additive, not in the
  single-core profile).

### (c) Every HTTP version from one table
- **13. Version-neutral handlers**: the router already binds `const http::request&` and
  `http::response&`; it gains a static assertion refusing a parameter whose type derives
  from either (`http2::response&`, later `http3::response&`), so a handler that names a
  version does not compile. The request's version stays readable as data.
- **14. Options and listeners**: `web::https{}` serves HTTP/1.1 over TLS on TCP 443;
  `web::h2{}` adds ALPN `h2` there; `web::h3{}` adds QUIC on UDP 443 with ALPN `h3`. Each
  requires `https` (a static assertion in the context, 0104 item 3). Port 80 is
  HTTP/1.1 only, with no HTTP/2 code. Under `web::ipv6` each port has one dual-stack
  listener that serves both families (IPv4 clients seen as IPv4-mapped addresses;
  `IPV6_V6ONLY` off on Linux), with one connection budget (amended at implementation).
- **15. ALPN**: the server's list is `h2, http/1.1` with `h2`, `http/1.1` without; a
  client that offers no ALPN gets HTTP/1.1; one whose offer shares nothing gets
  `no_application_protocol` (RFC 7301 3.2). After the handshake `https_server`
  dispatches on `alpn()` to `http::serve_connection` or `http2::serve_connection`.
- **16. The awaited kind over h2 and h3**: `http2`'s server gains `http`'s awaited
  handler kind (decision 0102): each stream's handler task runs as a child of the
  connection, at most `SETTINGS_MAX_CONCURRENT_STREAMS` (8 on the hosts) at once, its
  response buffered, its frame from the request's arena; with 13j's per-stream failure
  table (500 before HEADERS, `RST_STREAM` after). Phase 11's HTTP/3 is written with both
  kinds from the start.
- **17. Alt-Svc**: emitted by the host, not the application: a prepared field the server
  settings append to every response (`server_settings::always_fields`, added to `http`
  and `http2`). On TCP 443 with `h3`: `Alt-Svc: h3=":443"; ma=86400`. On port 80: every
  TLS alternative enabled (`h3=":443"; ma=86400, h2=":443"; ma=86400`, as applicable)
  (RFC 7838 2.1). None over HTTP/3. Emission needs no Alt-Svc parser; phase 11's client
  half stays phase 11's. `Upgrade: h2c` is ignored and the h2c preface is not
  recognized on port 80 (RFC 9113 3.1).
- **18. The certificate made at boot**: `web::https{}` with no credentials asks for it;
  given credentials, it uses them (the web-app's test credentials stay). At start the
  host draws a P-256 key from its DRBG (seeded from the entropy source); the key lives
  for the boot. When the address set first becomes non-empty, and whenever it changes
  (a DHCP lease bound or lost, an IPv6 address added or removed), the host issues a
  certificate: v3, serial 16 random bytes with the top bit clear, subject and issuer
  `CN=<label>.local` (or `CN=vtr` without mDNS), validity from 2026-01-01T00:00:00Z to
  99991231235959Z (RFC 5280 4.1.2.5: no defined end; the image may have no time),
  basicConstraints cA false (critical), keyUsage digitalSignature (critical), extKeyUsage
  serverAuth, subjectKeyIdentifier (RFC 7093 method 1: SHA-256, leftmost 160 bits),
  SAN dNSName `<label>.local` (with mDNS) and one iPAddress per address, ecdsa-with-SHA256.
  Two certificate buffers alternate: a handshake reads the chain only inside one
  synchronous write, so a reissue between tasks on the host's core is safe.
- **19. The writer in `x509`**: `x509/der_writer.hpp` (tag, length, value into a caller's
  buffer, lengths backpatched; `out_of_space` thrown when the buffer is too small: the
  caller sized it) and `x509/issue.hpp` (`issue(const leaf_profile&, spki, signer, out)`
  for exactly the profile in item 18). `x509` still names no algorithm: the signer is a
  callable taking the TBS bytes and returning a DER signature, the SPKI bytes the
  caller's. Fuzzed by `x509_write_fuzz` (random profiles written, parsed by `x509::parse`,
  every field equal). The console prints, at each issue, the certificate's SHA-256
  fingerprint and the public-key pin (`sha256//` base64 of the SPKI hash, curl's
  `--pinnedpubkey`); `web::tls_identity` is a state object (with `https`) a handler takes
  to serve both, hello.cpp's `/cert`.

### (d) The event log
- **20. The library**: libraries/core/log (`vtr::log`), standalone and freestanding,
  depending on `core` and `time` only. A record is fixed-size (192 bytes by default):
  a raw monotonic instant, a level (`debug`, `info`, `notice`, `warning`, `error`), a
  category id, a pointer to a compile-time message, up to 6 typed field values (signed,
  unsigned, double, bool, duration, IPv4, IPv6, text) and 64 bytes for the texts the
  fields copy (truncated past that, flagged). Messages are templates:
  `log.info<cat::dhcp, "lease {addr} for {lease_s}s">(addr, seconds)`; the placeholder
  names are the fields' names and their count is checked at compile time. Formatting is
  the sink's: a text sink substitutes, a structured sink gets name, type and value.
- **21. The ring**: per core, `ring_records` records (64 by default), single producer
  (task context on that core; interrupt handlers do not log) and single consumer. A full
  ring drops the record and counts it; the drain writes a `log`-category warning with
  the count before the next record. The single-core profile's ring has no atomics; a
  multicore build's rings are SPSC with the drain on core 0, merged by instant, ties by
  core.
- **22. Sinks**: `log::sink<S>`: either `void write(const log::record&) noexcept`, called
  by the drain task, or `task<void> send(const log::record&, io::cancel_token)` for a
  sink with I/O of its own (the 12b remote sinks; none in 12g). Several sinks are
  `log::sinks<A, B, ...>`, a tuple the drain writes in order. The drain task yields to
  the executor every 8 records. A logger is `log::logger<Config, Sinks>`; `Config` gives
  `min_level` and `enabled<Category>`, checked by `if constexpr`. No sink, or a level or
  category compiled out, generates no code at the call site (a gate, item 31).
- **23. The console sink** (`log` itself): one line per record,
  `HH:MM:SS.mmm` UTC once a wall clock is synchronized, uptime `+S.mmm` before, then a
  level letter, the category, the message. ANSI SGR colors by level and category; bytes
  below 0x20, 0x7F and ESC in field texts are written as `\xNN`, so a request path cannot
  drive the terminal. On Linux, stderr, colored when `isatty(2)` and `NO_COLOR` is unset
  or empty; on the images, the serial console, colored (tests strip SGR).
- **24. The host's events, through the host's seams**: DHCP and SLAAC/DHCPv6 address
  changes (the UEFI set's `address_changed`, and the address set compared after each
  router-advertisement or `dhcp6` report); DNS queries, answers and failures through a
  host decorator over the resolver (`dns::connector` is generic over `Resolver` already);
  NTP adjustments (`on_adjust`) and association events (a new `on_event` callback in
  `ntp::full_client`, shaped as `on_adjust`, which the service needs for item 9 anyway:
  the one library change); each request (method, target, version, status, duration) in
  the host's wrapper around the router, which sees every version; TLS handshakes
  (ALPN, SNI, the alert on failure) in `https_server`; mDNS probing, announcement and
  conflicts in the mDNS part. A handler may take `web::event_log&` and log in category
  `app`.
- **25. The option**: `web::event_log{}` (`<vtr/web/log.hpp>`), with an optional minimum
  level. Sinks are the host's choice: the serial console and the display on the images,
  stderr on Linux, a recording sink in the twin. Without it the host keeps today's
  direct prints and links no `log` code. The ready line and boot timing stay direct
  prints either way: tests read them. (Amended by decision 0284 item 8: the option and
  the application's logging move to `vtr::app` as `app::event_log`.)
- **26. The display, portable part**: libraries/media/text-grid (`vtr::text-grid`),
  freestanding, depending on `log` for its sink header only: a `framebuffer_view` (base,
  width, height, stride in pixels, a pixel format: RGB or BGR 8:8:8:8, or channel masks
  with contiguous bits of any width up to 8), the font, a 16-entry palette in sRGB
  converted once to the pixel format, a grid of cells, and `text_grid::log_sink`. The
  grid is width/(8s) columns by height/(16s) rows at integer scale
  s = max(1, min(width/1280, height/720)); row 0 is the status line (address, uptime,
  requests served, last NTP sync), the rest the log, long lines wrapped with an indent.
  Scrolling moves the head of a ring of cell rows in RAM; painting writes dirty rows only
  and never reads the framebuffer, coalesced to at most one paint per 50 ms.
- **27. The font**: `vtr-8x16`, glyphs 8 by 16, drawn for this project as text bitmaps
  (libraries/media/text-grid/font/vtr-8x16.txt, one `#`/`.` row per pixel row, under
  the project's license; drawn from scratch, not traced from another font) and turned
  into a constant table by tools/font/gen_font.py, whose output is checked in and
  checked fresh by `ci.sh deps`. It covers U+0020 to U+007E, the box-drawing set
  `─│┌┐└┘├┤┬┴┼`, the arrows `←↑→↓`, `·…°µ` and U+FFFD for anything else.
- **28. The display, `hal/` part**: `hal/uefi`'s `gop.hpp` finds the Graphics Output
  Protocol before ExitBootServices and records the mode the firmware chose (no mode
  set): the base, size, resolution, stride and format; PixelBltOnly or no GOP means no
  display and the console sink alone, with no error. The platform keeps that range out
  of every region it gives an allocator and maps it write-combining where the page
  tables allow (x86-64 PAT), Normal Non-cacheable on AArch64. The query is linked only
  when the image has the display sink (a link-time selection, as 0105 item 5's capture);
  the worker picks the mechanism by measuring that an image without it is unchanged.

### (e) IPv6 and mDNS
- **29. `web::ipv6{}`**: on the UEFI hosts, SLAAC (the native stack, `ipv6_addresses`
  sized by the option's `needs`), `dhcp6` in the mode the router advertisement asks
  (managed or other-only, for DNS servers), the resolver asking AAAA as well as A, every
  listener dual-stack as item 14 says, NTP over either family. On Linux the same: one
  dual-stack listener per port (`IPV6_V6ONLY` off) over 11b's IPv6 hosted sockets. The
  web-host README's "IPv6: none is wired" line goes.
- **30. mDNS**: `web::mdns("vtr")` answers A and, under `ipv6`, AAAA (the dual-stack
  responder) and advertises `_http._tcp`, and `_https._tcp` with `https`. The Linux host
  gains an mDNS part: port 5353 shared with avahi (`SO_REUSEADDR`, RFC 6762 15.1), the
  interface of the default route unless `--interface IF`, the addresses read again on each
  rtnetlink message about links, addresses and IPv4 routes (no lease event on Linux).
  `web::mdns` takes no runtime interface: the interface is the host's.
  - Amended (2026-12-16, at implementation): `SO_REUSEPORT` alone gets EADDRINUSE beside
    avahi, which runs as another user; `SO_REUSEADDR` binds, measured on both families.
    A unicast datagram then reaches one of the sockets only, so the first probe (QU) may
    lose its unicast answer to avahi's socket; multicast reaches both. The 10 s poll was
    replaced by rtnetlink (`RTMGRP_LINK`, `RTMGRP_IPV4_IFADDR`, `RTMGRP_IPV6_IFADDR`,
    `RTMGRP_IPV4_ROUTE`): no stale addresses and no periodic wakeup, for about the poll's
    code.
- **33. The Linux host's name servers and address selection under `web::ipv6`**
  (proposed, 2026-12-16; not yet accepted by the owner). The OS owns the addresses and
  the routes, so the host selects with what it can see: resolv.conf's servers and the
  answers.
  - Name servers: every `nameserver` line of `/etc/resolv.conf`, in the file's order, of
    either family (an IPv4 one at its mapped address over a dual-stack socket; a
    link-local one skipped: the sockets name no interface), at most three
    (`dns::parse_resolv_conf` into IPv6 addresses). Without `web::ipv6`, its IPv4 ones
    alone, as before.
  - NTP: the part's sockets and resolver are dual-stack; the pool takes AAAA records,
    and A records (mapped) when the name has none (`dns::named_pool`, as on UEFI).
  - Fetches: `web::fetcher`'s type cannot depend on the options, so the Linux fetcher is
    always dual-stack, and the run decides at start whether it asks AAAA
    (`fetch_resolver`): with `web::ipv6` the connector asks AAAA, then A (not after an
    NXDOMAIN: RFC 8020), and tries the addresses with the families interleaved, IPv6
    first (RFC 8305 section 4 with a First Address Family Count of one; RFC 6724 section
    6's default policy table puts IPv6 above IPv4-mapped). It leaves source selection
    and RFC 6724's other destination rules to the kernel, which fails an unreachable
    family's connect at once, so the next address is tried. Without `web::ipv6` it asks
    A alone and connects over IPv4. The connector's family is the stream source's, fixed
    at compile time (`dns::connector`): a program that connects over IPv4 links none of
    it.
  - Not done (an open 12g item): RFC 8305's racing, sections 3 (the AAAA and A queries
    sent together) and 5 (a next attempt started 250 ms after the last, without waiting
    for it to fail): this connector waits for each answer and each attempt in turn, an
    attempt bounded by `connect_config::attempt_timeout`.

### (f) One example, and the minimal one
- **31. Gates**: tests/hello-minimal/minimal.cpp (hello.cpp's first three routes, no
  option) builds on every host as `hello_minimal` and holds
  `hello_minimal_footprint_no_<part>` for `tls`, `h2`, `h3`, `x509_writer`, `mdns`,
  `ipv6`, `ntp`, `json`, `log`, `display`, `trace`, `test_services` and `fetch` (each a
  `--forbid` of that part's symbols). It moves first, before (f), and each part adds its
  gate in the commit that adds the part. `hello_web`'s gates become one `--require` gate
  per selected part. The root README's "What is in the image" table gives both images.
- **32. hello.cpp**: at most 60 lines, counted in its README: `/`, `/items/{id}` and
  `POST /items` (a fixed `item` array, 507 when full), `/now` (JSON once (a) lands),
  `/cert`, `/fail` and `/fail/plain`, and one `run` call naming its options.
  `hello_web_https` and `hello_web_mdns` and their sources go once hello.cpp has `https`
  and `mdns`; their tests become cases of `hello_web_twin` and `hello_web_qemu`.

## Amendments at acceptance (the owner, 2026-12-14)

- **A1. A pool, not a server.** `pool.ntp.org` is a pool: each DNS answer is a few random
  servers (with a short TTL), and a client is meant to use several of them as independent
  sources. `web::ntp` treats a name as a pool, as chrony's `pool` directive does, and the
  `ntp` library supports it (not only the host):
  - every resolved address is its own source in the engine's selection (falseticker
    rejection, clustering, combining), never one server with fallbacks;
  - `.servers` (default 4) is the most sources kept at once; the service keeps resolving
    until it has that many distinct addresses or the name gives no new ones, mixing A
    and AAAA under `web::ipv6`, one association per address;
  - a source is replaced by a fresh address when it is unreachable for `unreach_polls`,
    ends with DENY or RSTR, or is rejected as a falseticker (or left unselected) for a
    set number of polls; the replaced address is not taken again for a while;
  - KoD RATE slows only that source;
  - a pool name with fewer good servers than `.servers` runs with what it has, and the
    stats say so.
  Tests: the twin's scripted DNS answers the pool name with rotating sets of addresses;
  cases for a dead server replaced, a falseticker replaced, a DENY replaced, a duplicate
  address in two answers polled once, an answer smaller than `.servers`, and selection
  across four sources with one falseticker (fixed seeds, loss).
- **A2. The time's quality on a page.** The demo serves its NTP state, not only the time:
  a route (`/ntp`, JSON, and the same in the HTML index) with the combined offset,
  jitter, frequency error (ppm), stratum, root delay and dispersion, leap indicator,
  poll interval, time since the last update, whether it is synchronized, and per source:
  address, reach register, stratum, offset, delay, dispersion, its selection state
  (selected, candidate, falseticker, unreachable) and when it was replaced. The data
  comes from `ntp`'s own statistics, exposed as a value type (no formatting in `ntp`);
  `web::wall_clock` gives the handler that value. The event log (part (d)) records each
  selection change, step and replacement, and the display's status line shows offset
  and stratum.
- **A3. Alt-Svc frames, and upgrading by them.** RFC 7838 section 4's HTTP/2 `ALTSVC`
  frame (type 0xa) is supported in both roles, not only the header:
  - server: with `web::h3{}`, the host sends an `ALTSVC` frame on stream 0 for its origin
    after the SETTINGS exchange, besides the header (item 17);
  - client (`http2`'s client and `web`'s fetcher, phase 11's client half): `ALTSVC`
    frames on stream 0 (with an origin) and on a request's stream are parsed, validated
    (an origin it is not authoritative for is ignored, RFC 7838 4) and fed to the same
    alternative-service cache the header feeds, honoring `ma` and `persist`; the next
    request to that origin tries the alternative (h3) and falls back to the current
    connection on failure, as the header path does;
  - the frame parser is fuzzed (`http2`'s frame fuzz target gains `ALTSVC` seeds), and a
    peer that sends `ALTSVC` where the RFC forbids it is ignored, not a connection error.
  Tests: the twin's h2 client receives the frame from the server and its next request
  goes over h3; a frame for a foreign origin is ignored; curl's `--alt-svc` cache and
  nghttp2's frame handling as external peers where they support the frame.
- Amended at implementation (the lead, 2026-12-15): `log` depends on `core`, `time`,
  `coro` and `async-io` (item 20 said core and time only: the address field types and
  item 22's `task<void>` and `io::cancel_token` live there; never the executor), and the
  record's size (192 bytes) and field count (6) are fixed, not configured.
- Amended at implementation (the owner, 2026-12-15): item 14's listeners are one
  dual-stack socket per port, not IPv6-only sockets beside IPv4 ones; the native stack's
  `tcp6_listen` takes a port from both families.
- **A4. The RTC's time, with its quality** (the owner, 2026-12-16: "`clock.now()` should
  return RTC time until NTP time is available, but also return the 'quality' of the time
  it is returning"; and "the log lines themselves will also show that time too rather
  than just '+...'"). Amends items 10, 23 and 24, where a host's real-time clock only
  seeded the NTP clock and `now()` stayed empty until NTP's first adjustment.
  - `wall_time` carries `time_quality`: `rtc` from the seed until the first step or
    slew (no offset, stratum or sync age claimed: stratum 16, leap 3), `synchronized`
    within `.holdover_s` of the last adjustment (its stratum, offset and age),
    `past_holdover` after that. `now()` is empty only with neither a seed nor an
    adjustment.
  - Past the holdover the time is still given (item 10 said empty). The clock runs on the
    frequency the discipline last set (RFC 5905 11.3's frequency correction), so its error
    grows only with the residual frequency error and the oscillator's wander since then:
    1 ppm is 86 ms over the default day's holdover, and even 10 ppm (a crystal through a
    large temperature swing) is 0.86 s a day. That stays "a reasonable approximation of
    the current instant in UTC" (RFC 9110 5.6.7) at Date's one-second resolution for a
    day or more, so the router keeps sending Date. `/now`, `/ntp` and the status line say
    "past holdover" plainly.
  - Date (`unix_time`, the router's date_source) only from NTP's time. RFC 9110 5.6.7: "A
    'clock' is an implementation capable of providing a reasonable approximation of the
    current instant in UTC. A clock implementation ought to use NTP ([RFC5905]), or some
    similar protocol, to synchronize with UTC." 6.6.1: "An origin server without a clock
    MUST NOT generate a Date header field." Nothing checks an RTC: the plausibility test
    only bounds it to the leap table's last change and 2^31 s after it. So an `rtc`
    reading sends no Date, and `synchronized` and `past_holdover` readings do.
  - `/now` answers whenever there is a time, the quality beside it:
    `2026-12-16T10:20:30.123Z (RTC, not synchronized)`, `... (NTP, stratum 2)`,
    `... (NTP, past holdover)`; 503 with Retry-After only while empty. `/ntp`'s
    "synchronized" line is "yes" only while `synchronized`.
  - The log's lines (item 23) are stamped with the RTC's time from its reading on, marked
    `~HH:MM:SS.cc` (approximate; centiseconds, so the stamp keeps `HH:MM:SS.mmm`'s 12
    columns and the 100-column fitting of the request and address lines holds), then
    NTP's `HH:MM:SS.mmm`; the uptime `+S.mmm` only with neither. The status line shows
    `~HH:MM:SS UTC` likewise. The seed's line says "time from the RTC: ..., not
    synchronized" (or why there is none), and NTP's first adjustment after it says "clock
    moved from the RTC's time to NTP's by ...".
  - Pay-for-use: the mark is selected at compile time by the host part that seeds (the
    UEFI and simulated hosts' with `web::ntp`): `log::console_sink<Out, true>`,
    `text_grid::marked_log_sink`, `host_events<..., true>`. A host that never has an RTC's
    time (Linux; any host without `web::ntp`) builds the plain ones, unchanged.
  - The TLS certificate does not read the clock: its validity is `x509::issue`'s fixed
    profile (item 18), and the HTTPS server's clock serves only tickets, which it does not
    issue. The Linux host still starts unseeded (its realtime clock as a seed is an open
    12g item).
- **A5. The offset a reading claims** (proposed, 2026-12-16; not yet accepted by the
  owner). Amends item 10's "the last adjustment's offset" and A4. On the Linux host, which
  has no seed, NTP's first step moves the clock from the leap table's last change to now:
  `/now` answered `"offset_s":313132452`, which a reader takes for an error estimate, and
  `/ntp`'s JSON said `"synchronized":false` (ntp's system variable, until the discipline's
  first update) while `/now` and the text page said synchronized. The twin, whose four
  servers slew in the step's instant, showed neither.
  - A reading's offset (`wall_time::offset`, `/now`'s `offset_s`) is the clock's offset
    from NTP's time as of the last adjustment: a slew's combined offset, or what a step
    left (the combined offset less the step: about zero), whether the step was from no
    time, from an RTC's seed or after the stepout. A step is not an error of the clock it
    set; from no time there was no clock to be off. The status line already showed this
    offset (`ntp_adjusted`'s), so `/now` and the display now agree.
  - A step's size is reported apart, where it is an event: the event log's "clock stepped
    by" and "moved from the RTC's time to NTP's by" lines, and `/ntp`'s step count. No
    member of `/now` carries it: alternatives were omitting `offset_s` after a step from
    no time (a reading whose members depend on its history, and still no error estimate)
    and a separate `stepped_s` (a number nobody acts on, which the log already gives).
  - `/ntp`'s JSON `system` says `synchronized`, `stratum` and `leap` as the text page
    does (`web::clock_system`): synchronized exactly while `/now` is, from the first step;
    the stratum and leap the clock's while ntp's system is not synchronized. The other
    members stay ntp's (RFC 5905 11.2's system variables).
  - Checked on the twin with one server and no seed, the Linux host's case
    (`hello_web_twin` "as on the Linux host, right after a first step from no time"), and
    on the hosts: `hello_web_linux` and `hello_web_qemu` bound `offset_s` by the same 2 s
    as the time.
- **A6. The clock moves to `ntp`, and the app names to `vtr::app` (decision 0284).**
  Item 7 of decision 0284 amends items 8 to 12: `web::wall_clock`, `web::wall_time` and
  `web::time_quality` become `ntp::wall_clock`, `ntp::wall_time` and
  `ntp::time_quality`; `web::time_status`, `web::time_source` and
  `web::replaced_time_source` become `ntp::service_status` and its parts; `time_page.hpp`
  and `time_json.hpp` move to `platforms/web-host/`; `web` keeps the `date_source`
  concept, matched by shape, and drops `ntp` and `timebase`; `ntp` becomes compiled or
  takes the clock inline. Its item 8 also moves the `web::event_log` option and the
  application's logging (item 25 and A2's names) to `vtr::app` as `app::event_log`, and
  the other host options of A1, keeping `web::https`, `web::h2` and `web::h3` in `web`.

## Consequences
- Dependency order. Can start now: (d) (`log`, `text-grid`, `gop.hpp`), (b) (the service
  and `ntp`'s `on_event`), (c)'s writer and certificate, ALPN dispatch and the awaited
  kind in `http2` (with 13j's per-stream table), (e) on UEFI and the Linux mDNS part,
  and item 31's minimal app. Waits: (a) for 12d's `json` (not for 13i); (e) on Linux for
  11b's IPv6 hosted sockets; h3 for 11b's verdict and phase 11's HTTP/3 with QPACK, last.
- Tests, by file: `json_fields_test`, `json_number_test`, JSONTestSuite, `json_*_fuzz`
  (12d); `web_json_test.cpp` (each 415, 400 pointer and 413 above, 201 with Location,
  the lease written in place, an oversized result 500), `web_json_fuzz` (accepted input
  rewritten and reread equal); `web_wall_clock_test.cpp` (empty before sync, holdover,
  Date omitted, `unavailable`'s field), `web_version_neutral_test.cpp` (a handler naming
  `http2::response` refused, by a `requires` check); `ntp_full_client_test`'s `on_event`
  cases; `http2_awaited_test.cpp` (streams awaiting at once, the bound, a throw per
  stream); `x509_writer_test.cpp` and `x509_write_fuzz`; `log_ring_test.cpp` (bounds,
  drops and their record), `log_format_test.cpp` (substitution, escaping, SGR, NO_COLOR),
  `log_sinks_test.cpp` (fan-out against a recording fake), `log_cores_test.cpp` (two
  threads, merged order), `log_footprint` (a compiled-out call is no code);
  `text_grid_test.cpp` (scroll, wrap, colors, each pixel format against images rendered
  from expected text), `text_grid_render_fuzz` (any bytes into the grid stay in
  bounds); `uefi_gop_test.cpp` (mode records, BltOnly); hello-web's twin gains a file per
  part in `hello_web_twin` (`sim/twin_json.cpp`, `twin_ntp.cpp`: sync, 503 before it,
  RATE, DENY with replacement, all unreachable with bounded sends, a falseticker among
  three, a 10 s step and a 50 ms slew, three seeds of loss; `twin_versions.cpp`: h1, h2
  and later h3 on one table, ALPN, Alt-Svc, a reissue on a new lease with the pin
  unchanged; `twin_log.cpp`; `twin_ipv6.cpp`: v6-only and dual-stack);
  `hello_web_qemu` gains chronyd as the upstream, curl `--http1.1`, `--http2` and
  `--http3-only` (or aioquic's client) with `--pinnedpubkey`, `--alt-svc` from h2 to h3,
  `-6` to the SLAAC address, and two display sizes (`VGA,xres,yres` and AArch64 `ramfb`)
  checked by a QMP `screendump` against the font's rendering of the serial log's text;
  `hello_linux_test.py` gains stderr colored on a pty, plain on a pipe and with NO_COLOR.
- Pay-for-use costs accepted: none in an application without the options (item 31's
  gates). With them: a 12 KB ring per core and a cell shadow (about 16 KB at 1024 by 768)
  with `event_log`; two certificate buffers (2 KB) with a generated certificate;
  `wall_clock`'s indirect call per read.
- Renames: `web::wall_clock` (concept) to `web::date_source`; every caller
  (`router.hpp`, the Linux host's `realtime_clock`, `examples/web-app`'s `front`) in the
  commit that adds the class.
- Known hazards accepted: a disabled log call still evaluates arguments with side
  effects; the certificate fingerprint changes on every boot and every address change
  (the pin changes only per boot); `pool.ntp.org` in a shipped product is against the
  pool's vendor policy (open question 1).
- Revisit if C++26 reflection is in the tree's compilers (items 1 to 2), if a board's
  display needs a mode set (item 28), or if 11b's verdict changes the stream contract
  under `http2`'s awaited kind.

### Open questions for the owner

Answered (the owner, 2026-12-14): all four as recommended.

1. NTP server: the NTP Pool asks vendors that ship a default configuration to use a
   vendor zone, not `pool.ntp.org`. Recommendation: hello.cpp names `pool.ntp.org` (a
   demo run by hand), the README says a product uses its own zone or servers, and the
   project asks the pool for a `vtr` vendor zone if the demo is ever distributed as an
   image.
2. Serial colors: ANSI colors on the images' serial console make raw serial logs harder
   to read in files. Recommendation: colored (the owner asked for color), stripped by the
   test helpers.
3. The certificate's key per boot: a key kept across boots needs storage (phase 12's
   `fat`) and is a secret at rest. Recommendation: per boot for 12g; a persistent key is
   a later option when a board has storage.
4. The font is drawn by an agent from scratch: 120 glyphs whose originality only review
   can check. Recommendation: keep it in-tree as decided; the alternative is a
   permissive font as data with a decision record (the "from scratch" rule covers code,
   not explicitly data).

## Evidence
- `research/web-minimal-api.md` sections 4 (binding, rejections, results) and 5 (the
  `json::fields` draft, 2026-12-13).
- 2026-12-14 reads: `http2/server.hpp` (`http2::response : http::response`; the buffered
  kind only), `tls/server.hpp` (`server_config::alpn`, `no_application_protocol`),
  `crypto/ecdsa.hpp` (P-256 sign), `x509` (reader only), `ntp/full_client.hpp`
  (`add_server`, `remove_server`, `on_adjust`), `ntp/engine.hpp` (RATE, DENY, RSTR,
  `unreach_polls`), `dns/connect.hpp` (`connector<Resolver, ...>`), `web/router.hpp`
  (the `wall_clock` concept), `netstack` README (IPv6 partial: no temporary addresses).
- The plan reorganization (plan/reviews/2026-12-14-plan-reorganization.md, approved
  2026-12-14): 12g, `json` without `pmr`, 11b's prototype forward and h3 last.
- RFC 7838 2.1, RFC 7301 3.2, RFC 9113 3.1, RFC 9110 6.6.1 and 10.2.3, RFC 5280 4.1.2.5,
  RFC 7093, RFC 6901, RFC 9457, RFC 6762 15.1; the NTP Pool's vendor guidance (vendor
  zones).
