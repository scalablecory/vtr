# dhcp

Status: experimental (0.1.0).

DHCPv4 client (RFC 2131, options RFC 2132) in `vtr/dhcp/dhcp.hpp`: message codec, and
`dhcp::client<Socket, Timers, Host>` generic over any `io::datagram_socket` bound to port 68,
any `io::timer_service`, and a `dhcp_host` that applies leases and probes addresses
(`net::dhcp_host_adapter` for the native stack).

States: INIT, SELECTING, REQUESTING, address probe (RFC 5227 ARP probe, DECLINE on
conflict, 10 s back-off), BOUND, RENEWING (unicast to the server at T1), REBINDING
(broadcast at T2), expiry (interface unconfigured, back to INIT). Retransmission backs off
exponentially from 4 s to 64 s with +/-1 s jitter. NAKs restart from INIT.

Not supported: option overload (52; such messages are ignored), INFORM, RELEASE on shutdown,
DHCP relays' giaddr, client-side lease persistence (INIT-REBOOT).

## Ownership, cancellation, allocation
The client borrows the socket, timer service, host and buffer pool; `run(token)` returns
when the token is canceled and unbinds the interface. No allocation.

## Verification
`tests/dhcp_test.cpp`: a scripted server on a simulated segment, covering bind and
renewal, silence with backoff, NAK, address conflict and DECLINE, and lease expiry after
server loss. The TAP integration test in `examples/web-app` takes a lease from dnsmasq.
