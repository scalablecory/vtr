// The Linux host has no part for web::mdns yet (decision 0104): <vtr/web/mdns.hpp> includes
// this, so an application that asks for mDNS does not build as a Linux process. The UEFI
// host and the twin serve it.
#pragma once

static_assert(false, "the Linux web host does not serve web::mdns yet (UEFI and the twin do)");
