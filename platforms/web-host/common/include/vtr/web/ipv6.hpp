// What an application includes to ask for IPv6 beside IPv4 (decision 0108 item 29):
// `web::ipv6` (<vtr/web_host/ipv6_option.hpp>), a host option `web::run<Api>(web::ipv6{},
// state...)` takes among the state. Each host supplies its part for it in
// <vtr/web_host/host_ipv6.hpp>. An application that does not include this has no IPv6
// code: its stack has no IPv6 tables, and its listeners and sockets are IPv4 ones.
#pragma once

#include <vtr/web/app.hpp>
#include <vtr/web_host/host_ipv6.hpp>
#include <vtr/web_host/ipv6_option.hpp>
