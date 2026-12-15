// The Linux host has no part for web::ipv6 (decision 0108 item 29: listeners per family need
// the hosted sockets' IPv6, which io_uring's do not have yet): <vtr/web/ipv6.hpp> includes
// this, and the host's run accepts the option and says on stderr that it serves IPv4 only
// (linux_host::unserved_ipv6). The UEFI host and the twin serve it.
#pragma once

#include <vtr/web_host/ipv6_option.hpp>
