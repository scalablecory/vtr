# `io::ipv6_endpoint` does not say on which link an address is good

Index: ids `EPZ-`. Subject: `io::ipv6_endpoint` and link-local IPv6 addresses.

Found while `net::find_services` was built (decision 0261, G), which finds neighbors that
have a link-local address and nothing else. Nothing was changed: `async-io`, `uring` and
`iocp` are the Linux lead's. "Measured" was run on Linux 6.18, "read" is from the code at
4874a69e5.

## What is so today

- **EPZ-01.** A program cannot connect to a neighbor at `fe80::...`. Every link has such
  addresses, so the system needs the link's number with it (RFC 4007 6; `sin6_scope_id`).
  An `io::ipv6_endpoint` is an address and a port.
  - Measured: a TCP connection through `net::system_network` ends with EINVAL, and the
    text of the failure says nothing of a link.
  - Read: `uring`'s `to_sockaddr` has no field to take the number from, and its
    `from_sockaddr` drops the kernel's. So a datagram or a connection that comes from
    `fe80::...` cannot be answered over an ordinary socket either.
  - Not touched by it: the sockets for multicast DNS, each of which is bound to one link.
  - Who meets it: a computer and a printer on a cable of their own, without a router or a
    DHCP server, with IPv4 off; most networks at home give IPv4 as well.
- `neighbors` keeps the number beside the endpoint meanwhile
  (`net::service_address::link()`), and prints it as systems do: `[fe80::1%3]:631`.

## The smallest change

A number in the endpoint, 0 for "none", which is every address that is good everywhere:

```cpp
constexpr ipv6_endpoint(const ipv6_address& a, std::uint16_t p, std::uint32_t link = 0) noexcept;
[[nodiscard]] constexpr std::uint32_t link() const noexcept;
```

1. `uring` and `iocp` put it into `sin6_scope_id`, and take it from there.
2. `io::text` writes `%3` behind the address when it is not 0. The longest text grows by
   11 characters.
3. `net::service_address` converts with its link, and `service_url` has to leave such an
   address out or to write it as RFC 6874 has it, which browsers refuse.
4. The native stack has one interface and passes the number over.

What has to be decided first is what it costs those who never need it. The endpoint has 18
bytes and would have 24 (by its fields, not measured), in each socket, connection and
datagram's metadata, of an image too. A number of 16 bits makes 20, and Linux numbers its
links with 31 bits. Two endpoints with different links would be unequal, which a table of
peers wants, and one filled from a text without a link would not match.

The other way leaves the endpoint alone: `net::system_network::connect` takes a
`net::service_address` besides. It costs nobody anything, and mends the connection alone,
not the datagram that is to be answered. Claude's reading: the number in the endpoint,
with the bytes measured first.

## Who gains

`neighbors`: `net.connect(printer.address)` for every printer in the list. `net-linux` and
`net-windows`: the line on `fe80::` under "Not supported" goes in both READMEs, and the
friction in 12m with it. A server hears its link-local visitors by an address that can be
answered.
