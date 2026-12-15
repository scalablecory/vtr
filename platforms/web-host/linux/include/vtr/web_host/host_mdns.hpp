// The Linux host has no part for web::mdns yet (decision 0104; 0108 item 30 describes it):
// <vtr/web/mdns.hpp> includes this, and the host's run accepts the option and says on
// stderr that the name is not announced (linux_host::unserved_mdns), so an application that
// asks for mDNS (hello.cpp) still builds and serves as a Linux process. The UEFI host and
// the twin serve it.
#pragma once

#include <vtr/web_host/mdns_option.hpp>
