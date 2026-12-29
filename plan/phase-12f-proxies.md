# Phase 12f: proxies and connection factories

*Milestone numbers below are the ones before 2026-12-28:
[old and new](done/README.md#the-milestones-old-numbers).*

Added on 2026-12-14 by the owner: HTTP proxies and SOCKS proxies that implement streams,
and one connection factory concept, so that a direct TCP connect and a connect through a
SOCKS proxy (which itself connects to the proxy with the TCP factory) are used through
the same interface. The `http` client is then updated to take a factory. It comes before
11e's connection pool, which is written on its factory concept.

**Reached when** a direct connect, SOCKS5 and HTTP CONNECT are one factory concept that
`http`'s client and `web`'s fetcher take, each tested against a server of its own, and the
review has nothing open.

## Where it starts

Today two shapes already exist and do not compose:

- `dns::stream_source` (`libraries/net/dns/include/vtr/dns/resolver.hpp`): a
  `connect(endpoint, token)` that yields a `byte_stream`. Implemented by the native
  stack (`net::`) and io_uring (`uring::`) TCP sources, through `io::legacy_stream_source`
  until E9 converts them.
- `dns::connector` (`libraries/net/dns/include/vtr/dns/connect.hpp`): a connect by name
  (resolve, then try each address), with its outcome as a `connect_status` value. The
  `web` fetcher (`web::basic_fetcher`) takes "a connector" by duck typing.

The `http` client (`http::client<Stream, Timers, Frames>`) takes a stream that is already
connected; it never connects.

## Order

1. The decision record and the concept, before any proxy code.
2. The direct factories (TCP by address, by name) on the concept; the existing callers
   moved onto it.
3. SOCKS5, then HTTP CONNECT, each as a factory over an inner factory, each with its own
   test server.
4. The `http` client and `web`'s fetcher on the factory, with proxy configuration.
5. The review.

It comes after 12d's `web` fetcher (which it rewrites) and 13j's E9 conversion of the
stream sources it builds on, and before phase 11's connection pool, which should be
written once, on the factory.

## Items

- [x] The decision record, for the owner: the... (done: plan/done/phase-12f-proxies.md)
- [ ] The direct factories on the concept: TCP by address (native stack, io_uring and
  the simulator: the three implementations `plan/rules.md` asks of an I/O abstraction, with one shared
  contract suite for factories), and by name (today's `dns::connector`). The callers
  moved: `web::basic_fetcher`, the hosts in `platforms/web-host/`, the resolver's TCP
  fallback. The contract suite covers: connected, refused, unreachable, the attempt
  deadline, cancel before and during, a stream that outlives its factory's call. Its first
  commit adds `dns` to `http`'s forbidden dependencies in `tools/check-deps/rules.json`
  (decision 0106 item 7), so the concept's home is enforced before any caller moves.
- [ ] SOCKS5 client as a factory over an inner factory (RFC 1928; username and password
  authentication, RFC 1929; no GSS-API, recorded as out of scope with its reason):
  - CONNECT only at first; BIND and UDP ASSOCIATE as unticked sub-items with a reason or
    done;
  - the destination sent as a domain name when given one (no local resolution, so names
    leak nothing to the local resolver), as IPv4 or IPv6 when given an address;
  - the result is the inner stream after the handshake, as an `io::byte_stream`: bytes
    the proxy sent after its reply are kept and read first, not dropped;
  - every reply field checked: version, reply code, reserved byte, address type, a
    domain-name length, short reads across the reply; the parser of the proxy's replies
    is untrusted input with a `vtr_fuzz` target and seeds;
  - a compliance matrix for RFC 1928 and RFC 1929 (`compliance.py`).
- [ ] SOCKS4 and SOCKS4a clients and servers (the owner, 2026-12-14; decision 0106 item
  12), each a factory over an inner factory like SOCKS5's and sharing its server's
  relay: SOCKS4 with an IPv4 destination, SOCKS4a with a name sent unresolved, the user
  ID from configuration, the reply codes 90 to 93 mapped as item 12 says. Their reply
  and request parsers are untrusted input (fuzz targets and seeds); a matrix cites the
  SOCKS4 memo and the SOCKS4a extension row by row; the external evidence runs curl
  `--socks4` and `--socks4a` against the server and the client against a SOCKS4 server.
- [ ] HTTP CONNECT tunnel client as a factory over an inner factory (RFC 9110 9.3.6,
  the authority-form target of RFC 9112 3.2.3): Proxy-Authorization (Basic, RFC 7617)
  from configuration, a 2xx as the tunnel and any other status as a refusal carrying
  its code, the response head parsed by `http`'s parser (no second parser), bytes after
  the head kept for the tunnel's first read, Content-Length and Transfer-Encoding on a
  2xx ignored, as RFC 9110 9.3.6 requires of a client. Over a TLS factory it is an HTTPS proxy. A compliance matrix of the
  CONNECT and authority-form rows, and a fuzz target on the head path if it is not
  already covered by `http`'s.
- [ ] HTTP forward proxy for plain `http://` (absolute-form requests, RFC 9112 3.2.2) in
  the `http` client: the request target in absolute form, the connection to the proxy,
  the proxy's errors as responses. `https://` always goes through CONNECT.
- [ ] Proxy servers, so each client has a peer in ctest and the stack can offer them:
  a SOCKS5 server (CONNECT, the two authentication methods) and an HTTP CONNECT proxy,
  each relaying between two streams obtained from a factory, with limits on connections
  and buffer room, an idle bound, and a refusal policy (which destinations are allowed;
  the default allows none, so a server is not an open proxy). Their request parsers are
  untrusted input: fuzz targets and seeds.
- [ ] External evidence: the SOCKS5 client against a real server and the server against
  real clients (curl `--socks5-hostname`, OpenSSH `-D` as a server, and one of dante or
  microsocks), and the CONNECT client against a real proxy (squid or tinyproxy) and the
  proxy against curl `--proxy`; installed under the user directory or skipped with a
  reason when absent. Each run in ctest under a minute.
- [ ] The `http` client on the factory: it connects through a factory it is given
  instead of taking a connected stream (the connected-stream form stays for callers
  that have one), with the proxy chosen by configuration (none, SOCKS5, CONNECT, forward)
  and, on Linux hosts, an optional reader of `http_proxy`, `https_proxy`, `all_proxy`
  and `no_proxy` in the format curl documents. `web::basic_fetcher` and hello-web's
  upstream fetch go through it; a hello-web test fetches through each proxy kind in the
  twin.
- [ ] A simulated twin: the proxies in the simulated network with fixed seeds and link
  faults (a proxy that stalls mid-handshake, resets, answers short), and on QEMU one
  image that fetches through a SOCKS5 proxy on the host.
- [ ] Benchmarks: the handshake cost and the relay throughput of the servers against a
  direct connection, with numbers and the machine in the READMEs.
- [ ] `adversarial-review` of the factory concept, the proxy clients and the servers;
  findings fixed or filed.
- [ ] The example proxy connects upstream for each request (WR-A4, S; from the
  whole-repository review, placed by the lead 2026-12-23): `stream` starts with
  `connect_upstream` (`examples/reverse-proxy/proxy_app.hpp`). Once the client's
  connection pool (11e) exists, the example takes its connections from it.
