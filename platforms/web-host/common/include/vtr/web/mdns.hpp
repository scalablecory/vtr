// What an application includes to ask for mDNS (decision 0104): `web::mdns`
// (<vtr/web_host/mdns_option.hpp>), a host option `web::run<Api>(web::mdns("vtr"), state...)`
// takes among the state: the host answers for vtr.local and advertises the table with
// DNS-SD. The UEFI host and the twin supply their part for it in
// <vtr/web_host/host_mdns.hpp>; the Linux host has none yet (including this there does not
// compile). An application that does not include this has no mDNS code.
#pragma once

#include <vtr/web/app.hpp>
#include <vtr/web_host/host_mdns.hpp>
#include <vtr/web_host/mdns_option.hpp>
