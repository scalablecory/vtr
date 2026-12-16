// What an application includes to ask for an IPv4 link-local address when DHCP gives none
// (decision 0112): `web::link_local` (<vtr/web_host/link_local_option.hpp>), a host option
// `web::run<Api>(web::link_local{}, state...)` takes among the state. Each host supplies its
// part for it in <vtr/web_host/host_link_local.hpp>. An application that does not include
// this has none of its code.
#pragma once

#include <vtr/web/app.hpp>
#include <vtr/web_host/host_link_local.hpp>
#include <vtr/web_host/link_local_option.hpp>
