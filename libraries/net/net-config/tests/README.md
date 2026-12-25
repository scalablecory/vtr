# net-config tests

`net_config_test` and its mutations (`mutations.json`) are summed up in `../README.md`,
"Verification". This page has what was tried by hand with real peers: a program with
net-config's objects on the native stack and a TAP device, in a network namespace without
a way out. The programs are not in the tree.

2026-12-24:

- BusyBox udhcpd: `any_address` got its address.
- Avahi 0.8: it found the `machine_name` and its service, and no longer after the goodbye;
  `find` gave an address that it publishes; the browser told of a service that came and
  went.
- dnsmasq 2.91, with DHCP, DHCPv6, router advertisements and DNS on one link, and
  `leased_address`, `any_address6` and a `resolver` over both on one stack:
  - A range of addresses (the M flag): Solicit, Advertise, Request and Reply; the address
    was ready 4.3 s after the start, renewed after half its two minutes, and released at
    the end. IPv4 was ready after 9.0 s, renewed and released likewise.
  - Stateless (`ra-stateless`): the stack's own address after 3.4 s, and an
    Information-request for the rest.
  - A range whose only address is reserved for another: "a server answers, but has no
    address for us", and the question again after 1, 2 and 4 s.
  - In the first two the `resolver` found a name's A and AAAA records over dnsmasq's
    server, before IPv4 was ready, and was told of a name that does not exist.
