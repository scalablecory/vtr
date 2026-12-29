# net

Networking from Ethernet frames to HTTP/2 and QUIC. Two kinds of library live here: the
native stack's codecs and state machines, which a no-OS composition runs over a packet
device, and the protocol clients and servers, which run over any stream or datagram
socket, the kernel's (`hal/linux/uring`) or the native stack's. Each library's README
cites the decision records behind it.

| Library | What it is for |
|---|---|
| [`ethernet`](ethernet/README.md) | Ethernet II framing and ARP for IPv4 |
| [`ip`](ip/README.md) | IPv4 and IPv6 header codecs, checksums, fragments |
| [`udp`](udp/README.md) | The UDP header codec with pseudo-header checksums |
| [`tcp`](tcp/README.md) | TCP as a sans-I/O state machine: sequence space, segments, timers, congestion control |
| [`netstack`](netstack/README.md) | The native stack for one interface: ties the above to an `io::packet_device` and offers streams, listeners and datagram sockets |
| [`phy`](phy/README.md) | Generic Ethernet PHY drivers over MDIO, for a MAC driver or a composition |
| [`dhcp`](dhcp/README.md) | The DHCPv4 client and its codec |
| [`dhcp6`](dhcp6/README.md) | The DHCPv6 client and its codec |
| [`linklocal`](linklocal/README.md) | IPv4 link-local addresses (RFC 3927) when DHCP gives none |
| [`dns`](dns/README.md) | The DNS codec and a caching stub resolver |
| [`dns-over-tls`](dns-over-tls/README.md) | A network whose names nobody on the way reads: they are asked for over DNS over TLS |
| [`mdns`](mdns/README.md) | Multicast DNS responder and DNS-SD, over IPv4 and IPv6 |
| [`network`](network/README.md) | A machine's network as one object, the same calls on each: the concept, the start of a program, and connecting to a name |
| [`network-testing`](network-testing/README.md) | A network that a test makes up, with web servers and others that misbehave, for the test of a program over `network` or `web-client`; hosted only |
| [`neighbors`](neighbors/README.md) | A name under `.local` for a program on any `network`, by which its neighbors find it, and it them |
| [`net-config`](net-config/README.md) | For a machine on `netstack`: its address, its name under `.local` and the services around it, an object for each, with the reason when there is none |
| [`net-config-testing`](net-config-testing/README.md) | A network in the program with servers, a router and neighbors, for tests of what uses `net-config`; hosted only |
| [`ntp`](ntp/README.md) | SNTP client and server over the NTPv4 wire format, and the full NTP client |
| [`ntp-keeper`](ntp-keeper/README.md) | The time by a time server's name, on any `network`: how wrong this computer's clock is, or a clock for a device without one |
| [`uri`](uri/README.md) | URI references (RFC 3986): parsing, decoding, normalization, resolution |
| [`http`](http/README.md) | HTTP/1.1 client and server, usable alone on any byte stream |
| [`field-coding`](field-coding/README.md) | HPACK's and QPACK's prefix integers, string literals and Huffman code |
| [`qpack`](qpack/README.md) | QPACK (RFC 9204): HTTP/3's field compression, sans-I/O |
| [`http2`](http2/README.md) | HTTP/2 with HPACK, reusing `http`'s handler types |
| [`web`](web/README.md) | Typed router over `http`'s handler: route tables as types, bindings, refusals |
| [`web-client`](web-client/README.md) | Asks a web server by its address, over http and https |
| [`web-json`](web-json/README.md) | JSON results and body parameters for `web`'s handlers, over `json` |
| [`web-server`](web-server/README.md) | A web server in your own program: one call serves a table of `web`'s routes on any `network` until it is told to end |
| [`memcached`](memcached/README.md) | A client for memcached: get, set and remove over one connection for each core |
| [`postgres`](postgres/README.md) | A client for PostgreSQL: rows as your own structs, many requests on few connections |
| [`quic`](quic/README.md) | QUIC version 1 and its packet protection, on `tls` |
| [`http3`](http3/README.md) | HTTP/3 (RFC 9114) server connection over `quic`, into `http`'s request type |

## How they depend on each other

`a <- b` means b depends on a:

```text
ip       <- udp, tcp, netstack
ethernet, udp, tcp <- netstack
netstack, dhcp, dhcp6, linklocal, dns, mdns, neighbors <- net-config
dns      <- mdns
network, mdns <- neighbors
http, field-coding <- http2
field-coding <- qpack
http, qpack, quic <- http3
dns      <- network
dns, network <- dns-over-tls
network, uri, http <- web-client
network, http, web <- web-server
network, dns, ntp <- ntp-keeper
```

`dhcp`, `dhcp6`, `dns`, `mdns`, `ntp` and `http` depend on no other library of this area:
they are written over `async-io`'s concepts, so one client runs on kernel sockets, on
`netstack` and in the simulator. `http` needs no executor, `uring`, TCP or TLS (a
checked rule). Outside the area: `ntp` uses `time/` (`timebase`, `estimation`), `quic`
uses `security/` (`crypto`, `tls`), `web-client` and
`dns-over-tls` too (`tls-connect`).

## Shared conventions

- **A sans-I/O core and a driver** (`.claude/rules/protocols.md`). `ip` and `udp` are
  codecs; `tcp`, `quic`, `http2` and `ntp`'s engine decide what to send in plain
  functions over state, with time passed in, and a driver does the I/O and the timers.
  `dhcp`, `dhcp6`, `dns` and `mdns` predate the shape: their state machines are
  coroutines of a `client<Socket, Timers, ...>` template.
- **Secrets and seeds from entropy.** An ISN secret, a transaction ID or a randomized
  delay comes from a `random` source the composition supplies; such config fields have
  no default.
- **Sized by the composition.** Table sizes and IPv6 (`netstack`'s limits) are
  compile-time choices, so a build that leaves a protocol out links none of it.
- **Compliance matrices.** Each RFC a library implements has a matrix in
  `research/protocols/compliance/` (`tools/compliance/compliance.py show SPEC`); the
  library's README names its matrices.
- **Every parser is fuzzed** (`fuzz/` in each library).
