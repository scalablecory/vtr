# 0106: Connection factories: one concept for direct, by-name and proxied connects

- Status: accepted (the owner, 2026-12-14: SOCKS4 and SOCKS4a supported; the rest
  decided by Claude under the owner's delegation, as written)
- Date: 2026-12-14
- Phase: 12f
- Governs: `libraries/io/async-io/`, `libraries/net/dns/`, `libraries/net/http/`,
  `libraries/net/web/`, `libraries/security/tls-stream/`, `tools/check-deps/rules.json`

## Context
The owner (2026-12-14): "HTTP proxies, SOCKS proxies. they should implement streams. we
should also have a 'connection factory' concept so that a TCP connect and a SOCKS proxy
connect (that in turn uses the TCP connect factory) can use a common factory interface.
and updating the HTTP client to use the factory."

Two shapes exist today and do not compose (phase 12f, "Where it starts"):
- `dns::stream_source` (`dns/resolver.hpp`): `connect(endpoint, token)` yielding a byte
  stream, for the resolver's TCP fallback. The native stack's and io_uring's TCP sources
  satisfy it; they throw (decision 0096), so the resolver takes them through
  `io::legacy_stream_source`, which turns every throw back into a code.
- `dns::connector` (`dns/connect.hpp`): resolve a name, then try each address with a
  per-attempt deadline; its outcome is a `dns::connect_status` value. `web::basic_fetcher`
  takes "a connector" by duck typing and maps that enum onto its own `fetch_status`.

`http::client<Stream, Timers, Frames>` takes a stream already connected. A proxy needs
three things neither shape has: a destination that may be a name nobody resolves locally
(SOCKS5's DOMAINNAME, CONNECT's authority-form), a factory that is itself built on a factory
(SOCKS over TCP, CONNECT over TLS over TCP), and a refusal that carries the proxy's own code
(RFC 1928 6's REP byte, an HTTP status).

The proxy clients and servers this enables are a new component (planned as `proxy`, in
libraries/net/proxy, namespace `vtr::proxy`); it does not exist yet.

## Alternatives
- **A virtual base** (`struct connector { virtual task<...> connect(...) = 0; }`): one
  interface type, nesting by pointer. Every connect pays an indirect call and a frame the
  compiler cannot elide; every stream it yields must be erased too (a virtual
  `byte_stream`), which every read and write then pays, in compositions that never pick a
  route at run time. Against strict pay-for-use. Rejected.
- **Type-erased only** (a `std::function`-like factory and an erased stream): the same
  costs as the virtual base without the inheritance, plus storage for the erased objects.
  Rejected as the only form; kept as an opt-in adapter (item 4), the one place the run-time
  choice is real (a proxy picked from configuration or the environment).
- **A callback factory** (`connect(to, on_done)` with a completion function): the shape of
  the completion-callback layer below the coroutines. Every caller of a factory is a
  coroutine (resolver, fetcher, http client, pool), so a callback would be wrapped back into
  an awaiter at every level; nesting callbacks also puts each level's state on the heap or
  in caller-provided slots by hand, which a coroutine frame does already. Rejected.
- **Extending `dns::stream_source` in place** (add a name form and a status): the concept
  lives in `dns`, so `http` would depend on `dns` to take a factory, and a proxy (which
  resolves nothing) would depend on a resolver's library. Its connect takes an endpoint
  type per source, which cannot carry a name. Rejected; it becomes the address factory
  instead (item 6).
- **Other libraries' shapes** (research references only, never copied). Boost.Asio's
  `async_connect(socket, endpoints)` and its resolver are two steps the caller sequences,
  with proxies left to third-party code over the socket type; its completion tokens adapt
  one operation to callbacks, futures or coroutines, which vtr does not need (coroutines
  only). curl and libcurl choose the proxy by option on one handle and implement each
  proxy kind inside the transfer state machine, not as composable layers. Rust's `hyper`
  takes a `Connect` service (`call(Uri) -> Future<Output = Result<Stream>>`), a tower
  layer per proxy, composed by nesting generics: the closest to this record. Taken from it:
  composition by nesting a generic over its inner connector. Not taken: a URI as the
  destination (a factory needs a host and port, not a scheme or path) and a single error
  type that loses which hop refused.
- **Chosen**: one concept with an associated stream type, factories as templates over an
  inner factory, an outcome value for every way the destination was not reached, and an
  opt-in erased adapter.

## Decision
- **1. The destination**: `io::destination` is an address and port, or a host name and
  port. IPv4 is held mapped (RFC 4291 2.5.5.2), as `io::ipv6_endpoint` holds it. A name is
  borrowed (a pointer and a length up to `name_max`, 255: RFC 1928 5's length byte), not
  copied: `connect` is awaited at once, so the caller's frame holds it, and a 255-byte
  array would sit in every nested frame. 32 bytes on x86_64. A factory that takes a name
  either resolves it (the by-name factory) or hands it on unresolved (a proxy: SOCKS5's
  DOMAINNAME, CONNECT's authority-form), so a name sent through a proxy never reaches the
  local resolver. A name longer than `name_max` is the caller's bug (`VTR_ASSERT`).
- **2. What a factory yields**: `io::connect_result<S>`, which is
  `std::expected<io::connection<S>, io::connect_outcome>`. A `connection` owns the stream
  (a `byte_stream`, moved out by the caller, which closes it) and names the peer reached:
  the address connected to, when the factory knows it (direct and by-name: the address
  tried; a proxy given an address: that address; a proxy given a name: unknown, as no
  proxy reports the address it reached in a form worth trusting). The stream outlives the
  `connect` call and may outlive nothing else: what it refers to (the stack, a ring, a
  factory's table of TLS states) must outlive it, as today.
- **3. The concept**: in a new header of `libraries/io/async-io/`, vtr/io/connect.hpp, beside
  `byte_stream`:

  ```cpp
  template <class F>
  concept connection_factory =
      requires(F& f, const destination& to, cancel_token stop, time::instant deadline) {
        typename F::stream_type;
        { F::takes_names } -> std::convertible_to<bool>;
        { f.connect(to, stop, deadline) } -> awaitable_of<connect_result<typename F::stream_type>>;
      } && byte_stream<typename F::stream_type>;

  template <class F>
  concept name_factory = connection_factory<F> && F::takes_names;
  ```

  `awaitable_of<A, R>`: an awaiter resuming with `R`, or an awaitable whose
  `operator co_await() &&` gives one (a `vtr::task`), so a direct factory returns its
  stack's connect awaiter (no coroutine frame) and a proxy returns a task. A proxy factory
  is a template over its inner factory and names its own stream type from the inner's:
  `proxy::socks5_connector<Inner>`, `proxy::connect_tunnel<Inner>`, `tls::connector<Inner>`
  (an HTTPS proxy is `connect_tunnel<tls::connector<tcp>>`; SOCKS through it is
  `socks5_connector<connect_tunnel<tls::connector<tcp>>>`). No virtual calls and no
  erasure in any of them. A proxy's stream is the inner stream after the handshake, with
  the bytes the proxy sent after its reply kept for the first reads (a lease, read
  first, never dropped). `takes_names` lets a composition check at compile time that a
  factory can be handed a name (the http client and a pool require `name_factory`); a
  name given anyway to an address-only factory throws `invalid_argument` (`unsupported`).
- **4. The erased adapter**: `io::any_connector<StreamBytes>` in its own header
  (vtr/io/any_connector.hpp, which connect.hpp does not include), opt-in for code that
  picks the route at run time. It refers to a factory (which must outlive it) through one
  function pointer, and yields `io::any_stream<StreamBytes>`: the concrete stream held in
  inline storage (no heap; a stream larger than `StreamBytes` fails to compile where the
  factory is wrapped) behind a table of functions. Each erased read and write is a task
  (a frame per operation from the composition's frame allocator), paid only by code that
  wraps. Its converting constructor excludes `any_stream` itself: unconstrained, Clang 20
  recurses in `std::movable<any_stream>` through it (GCC 14 accepts it; Evidence).
- **5. Errors** (decision 0096): a connect that did not reach its destination is a value,
  a `connect_outcome` of three fields:
  - `status`, one vocabulary for every factory: `canceled` (the caller's token, 4.5),
    `timed_out` (the caller's deadline), `name_not_found` (the local resolver: no such
    name, no address), `resolver_failure` (the local resolver otherwise: timeout,
    SERVFAIL, no servers), `refused`, `unreachable`, `proxy_refused` (the proxy's policy),
    `proxy_auth_failed` (the proxy refused the credentials or offered no acceptable
    method), `proxy_failure` (any other refusal by the proxy, and a proxy that closed
    before its reply), `no_resources` (a slot or buffer the caller can wait for, 4.4);
  - `origin`: `local`, `resolver`, `socks5` or `http_connect`, the one that set `code`;
  - `code`: the refuser's own code unchanged (the REP byte, the HTTP status, the
    `dns::status`, or the `io::error` of a local connect), so nothing the proxy said is
    lost to the mapping. In a chain the first hop that refuses ends the connect, so one
    code is enough.

  These are values by 0096 item 4.2: a connect is one exchange of the caller's own loop
  (the next address, the next route, a direct fallback, the status a fetcher reports), and
  the caller branches on the reason. It is the reading R3 gave a refused accept. What
  throws: the proxy broke its protocol (a version or reserved byte, an address type or
  length out of range, an unassigned authentication method, a malformed HTTP head):
  `protocol_failure` with `proxy::error` as the detail; the inner stream failing during
  the handshake (a reset or I/O failure mid-reply): what the stream throws
  (`connection_failure`, `io_failure`), as any stream's failure throws (4.6); a name given
  to an address-only factory: `invalid_argument` (`unsupported`); `std::bad_alloc` for a
  frame. Malformed proxy replies come once per connection, not at line rate, so a throw is
  4.6, not 4.3.

  The mappings (the code is kept in every case):

  | Source | `status` |
  |---|---|
  | SOCKS5 X'00' | the stream (no outcome) |
  | SOCKS5 X'01' general failure, X'07' command not supported, X'08' address type not supported, X'09' to X'FF' unassigned | `proxy_failure` |
  | SOCKS5 X'02' not allowed by ruleset | `proxy_refused` |
  | SOCKS5 X'03' network unreachable, X'04' host unreachable, X'06' TTL expired | `unreachable` |
  | SOCKS5 X'05' connection refused | `refused` |
  | SOCKS5 method X'FF' (no acceptable method); RFC 1929 status other than X'00' | `proxy_auth_failed` |
  | CONNECT 2xx | the stream; Content-Length and Transfer-Encoding ignored (RFC 9110 9.3.6: "A client MUST ignore") |
  | CONNECT 407 | `proxy_auth_failed` |
  | CONNECT 403 | `proxy_refused` |
  | CONNECT 502, 503, 504 | `unreachable` |
  | CONNECT any other status (1xx is read past as for any request; 3xx, other 4xx and 5xx) | `proxy_failure` |
  | The proxy closes before its reply is whole | `proxy_failure`, code 0 |
  | A direct connect: RST; ICMP or no route; the stack's own SYN limit | `refused`; `unreachable`; `timed_out`, code `io::error` |

  X'06' and 504 are not `timed_out`: that status means the caller's own deadline, which
  the caller set and may retry differently; a proxy's timeout is the far side's, and is
  reported as unreachable with the proxy's code. A proxy that reports a failed name
  lookup uses X'04' or a 502 or 503 (there is no SOCKS5 or HTTP code for it), so a
  proxied `name_not_found` cannot be told apart: it is `unreachable` with the code.

  The direct factories return their stack's refused, unreachable and SYN-timeout as these
  values through `io::raise_failures` with a predicate that keeps them (`completion.hpp`):
  no catch. This changes what an active open throws today (`io/concepts.hpp`'s header
  comment and `uring::connect`'s Throws line say `connection_failure` for refused,
  timed out and unreachable): the factory is the one signature of an active open (0096
  item 12), and the stacks' throwing connect functions become the direct factories in the
  same item that moves their callers (phase 12f's second item).
- **6. The existing shapes**: the TCP sources (`net::tcp_stream_source`,
  `tcp6_stream_source`, `uring::tcp_stream_source`) become the address factories
  (`takes_names` false), and the simulator's on the native stack over the simulated
  network, the third implementation `plan/rules.md` asks of an I/O abstraction; their
  `stream_source` contract suite (`io/testing/stream_source_contract.hpp`) becomes the
  factory contract suite. `dns::connector` becomes `dns::by_name<Resolver, Inner, Timers>`,
  a `name_factory` over any address factory (an address destination goes straight to
  `Inner`), and `dns::connect_status` and `web`'s mapping of it give way to item 5's
  vocabulary. The resolver's TCP fallback takes a `connection_factory`, so
  `dns::stream_source` and `io::legacy_stream_source` go with their last callers.
- **7. Where it lives, and the dependency lists**: the concept, `destination`,
  `connect_outcome` and `connection` in `async-io` (it depends on `core`, `buffer`, `coro`
  and `time` only); the erased adapter in `async-io` too, in its own header; the by-name
  factory in `dns`; the TLS factory in `tls-stream`; SOCKS and CONNECT in `proxy`. So
  `http` takes a factory with no dependency on `dns` or `proxy`. In
  `tools/check-deps/rules.json`, `forbidden_transitive`: `http` gains `dns` and `proxy`
  (the CONNECT client parses with `http`'s response parser, so `proxy` depends on `http`
  and the reverse would be a cycle); a new `proxy` entry forbids `executor`, `uring`,
  `tcp`, `netstack` and `dns` (a proxy client resolves nothing and runs over any inner
  factory); `forbidden_kinds_transitive` gains `proxy`: driver, platform, hosted.
- **8. Deadlines, cancellation and the timer**: `connect(to, stop, deadline)` must end by
  `deadline` (`time::instant::max()`: no bound) and at `stop`. A factory that waits holds a
  reference to the composition's `io::timer_service` (on its own core, decision 0093) and
  arms at most one deadline per connect on a linked cancel source, owned by the connect's
  frame: the earlier of the caller's `deadline` and its own bound (the by-name factory's
  per-attempt bound, a proxy's handshake bound). It passes the inner factory its linked
  token and `instant::max()`, so a chain arms one timer per level that has its own bound
  and the innermost direct connect arms none; when its linked token fires and the caller's
  did not, it reports `timed_out`. A direct factory given a finite deadline and called
  alone arms its one deadline the same way. Canceling at any point ends the connect with
  `canceled`; a stream already made by an inner level is closed before the outcome is
  returned. After any failure the caller suspends before connecting again (CLAUDE.md,
  "Failures are not timeouts"); a factory never retries a refusal itself, except the
  by-name factory moving to the next address.
- **9. Pay-for-use**: a composition with no proxy instantiates none of `proxy`'s templates,
  holds no proxy configuration (it lives in the proxy factory objects, not in
  `http::client_config` or `web`'s settings), and links nothing of `any_connector`. Gate:
  `footprint.py check` on `hello_web` and the web-host images with `--forbid "vtr::proxy::"`
  and `--forbid "any_connector"` (the pattern `web`'s `http_hello` gate uses), and a
  `.text` comparison of `hello_web` before and after the direct factory replaces the
  connector, recorded in the second item's evidence.
- **10. The http client**: `http::client<Stream, ...>` keeps its connected-stream
  constructor unchanged. A second form, `http::connecting_client<Factory, Timers, Frames>`
  over a `name_factory`, holds a reference to the factory and one connection: it connects
  to the request's host and port through the factory, runs an `http::client` over the
  stream, and keeps the connection for the next request to the same destination when the
  response allows. A forward proxy for `http://` (RFC 9112 3.2.2) is its configuration,
  not a factory: the destination is the proxy and the request target is absolute-form;
  `https://` goes through a CONNECT factory instead. Which proxy is used (none, SOCKS5,
  CONNECT, forward) is chosen at compile time by the factory type, or at run time by an
  `any_connector` over the configured choice.
- **11. A pool's key** (phase 11): a connection is keyed by (the factory object, the
  destination): the factory's identity fixes the route, the proxy and its credentials, and
  TLS when the factory is a `tls::connector`; the destination is compared as given (a name
  case-insensitively, not resolved; an address and port as is), with the name copied into
  the pool's entry. A forward proxy's connections are keyed by the proxy's destination and
  serve any `http://` origin. The pool needs nothing from the concept but item 2's
  connection and this key.
- **12. SOCKS4 and SOCKS4a** (the owner, 2026-12-14: supported, beside SOCKS5). Each is a
  factory over an inner factory, client and server, as SOCKS5 is. SOCKS4 sends an IPv4
  address only (a name, or an IPv6 address, given to a SOCKS4 factory is
  `invalid_argument`, as for an address-only factory); SOCKS4a sends a name unresolved.
  The user ID is configuration. Item 5's `origin` gains `socks4`; its reply codes map:
  90 (granted) is the tunnel, 91 (rejected or failed) `proxy_refused`, 92 and 93 (no
  identd, or identd's user differs) `proxy_auth_failed`, the code kept. They are not
  RFCs, so their conformance reference is the protocol's published description (the
  SOCKS4 memo and the SOCKS4a extension), cited row by row in a matrix like an RFC's;
  their parsers are untrusted input with fuzz targets, and the external evidence adds a
  SOCKS4 peer (curl `--socks4` and `--socks4a`; dante's SOCKS4 support).

## Consequences
- One interface for every way of reaching a peer: the resolver's TCP fallback, the
  fetcher, the http client and the pool take a factory, and any of them runs through a
  proxy by its type.
- Each proxy level adds a coroutine frame per connect (Clang elides it into its caller
  when awaited at once, decision 0096 item 5) and its stream type wraps the inner one; a
  read through a SOCKS stream is one inlined forwarding call, not an indirect one.
- The erased adapter costs a frame per read and write; a composition that picks its proxy
  at run time pays it on every byte path, and one that does not pays nothing.
- An active open's refused, unreachable and timed out become values where they throw
  today: `io/concepts.hpp`'s comment, `uring::connect`'s Throws line and the
  `stream_source` contract suite change with the second item.
- `web::fetch_status`, `dns::connect_status` and `dns::connection` are replaced by item
  5's vocabulary; their callers move in the second item.
- The plan's CONNECT item said a Content-Length on a 2xx is refused; RFC 9110 9.3.6 says
  the client MUST ignore it, so the item now says ignored.
- Revisit if a destination needs more than a host and port (a SOCKS5 UDP ASSOCIATE or BIND
  is a different operation, not a connect), or if a composition needs a run-time choice
  among a closed set cheaply enough that a variant-dispatching factory beats the erased
  adapter.

## Evidence
- 2026-12-14, a `tools/probe.py` probe (not committed): the concept and `destination` as
  above; a fake direct TCP factory whose connect is a plain awaiter; `socks5_connector`,
  `connect_tunnel`, `tls_factory` and `by_name` skeletons over an inner factory (no
  protocol); `socks5_connector<connect_tunnel<tls_factory<tcp>>>` satisfying
  `name_factory`, with the stream type
  `prefixed_stream<prefixed_stream<tls_factory<tcp>::stream_type>>`; `any_connector<64>`
  over the nested type. Compiled and run with g++-14 and clang++-20 (C++23, -O2): the
  nested connect gives a stream, a SOCKS refusal gives `proxy_refused` with code 2, the
  tunnel's 407 gives `proxy_auth_failed` with code 407, the erased connect gives a stream;
  `sizeof(io::destination)` is 32. The first Clang build failed on `any_stream`'s
  unconstrained converting constructor ("satisfaction of constraint 'std::movable<S>'
  depends on itself"), which GCC accepted; constraining it to exclude `any_stream` fixed
  it (item 4).
- RFC 1928 section 6 (the REP values and "the SOCKS server MUST terminate the TCP
  connection shortly after sending the reply" on failure) and RFC 9110 section 9.3.6 (a
  2xx forms the tunnel; "A client MUST ignore any Content-Length or Transfer-Encoding
  header fields received in a successful response to CONNECT"; any other response means
  no tunnel), read from rfc-editor.org on 2026-12-14.
