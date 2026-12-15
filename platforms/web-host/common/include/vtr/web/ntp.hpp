// What an application includes to take the time from NTP (decision 0108 items 8 to 12):
// `web::ntp` (<vtr/web_host/ntp_option.hpp>), a host option
// `web::run<Api>(web::ntp("pool.ntp.org"), state...)` takes among the state: the host
// keeps a pool of sources from that name, polls them, and disciplines a `web::wall_clock`
// (<vtr/web/wall_clock.hpp>) that a handler takes by reference and the router sends as
// Date, and whose state <vtr/web/time_page.hpp> renders (`web::time_status_page`, a
// handler). Every host supplies its part in <vtr/web_host/host_ntp.hpp>. An application
// that does not include this has no NTP code.
#pragma once

#include <vtr/web/app.hpp>
#include <vtr/web/time_page.hpp>
#include <vtr/web/wall_clock.hpp>
#include <vtr/web_host/host_ntp.hpp>
#include <vtr/web_host/ntp_option.hpp>
