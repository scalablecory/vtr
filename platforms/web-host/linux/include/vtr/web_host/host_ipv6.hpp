// The Linux host's part for web::ipv6 (decision 0108 items 14 and 29), which
// <vtr/web/ipv6.hpp> includes: the option alone. The OS owns the addresses (SLAAC, DHCPv6)
// and the resolver's servers; the host's run makes each listener (HTTP, HTTPS) one
// dual-stack io_uring socket on the unspecified address (uring::tcp6_listener, IPv4
// clients seen mapped), prints the ::1 serving lines beside 127.0.0.1's, and names ::1 in
// its self-signed certificate (<vtr/web/app.hpp>, <vtr/web_host/host_https.hpp>).
#pragma once

#include <vtr/web_host/ipv6_option.hpp>
