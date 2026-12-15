// hello.cpp's table with mDNS: what an application adds to be found as vtr.local (decision
// 0104), shown without changing hello.cpp. The host answers for vtr.local and advertises the
// table as `_http._tcp` with DNS-SD, beside port 80 as before.
//
// hello.cpp defines app_main; it is included here with that entry renamed, so this file's
// app_main is the one the host calls. An application written for mDNS would just pass the
// web::mdns argument in its own app_main; hello.cpp's /now takes the NTP clock, so this
// passes web::ntp as hello.cpp's does.
#include <vtr/web/mdns.hpp>

namespace vtr::platform {
int hello_plain_main() noexcept; // hello.cpp's app_main, renamed below
} // namespace vtr::platform

#define app_main hello_plain_main
#include "../hello.cpp"
#undef app_main

int vtr::platform::app_main() noexcept {
  return web::run<api>(store{}, web::mdns("vtr"), web::ntp("pool.ntp.org"));
}
