// The UEFI host's part for web::https (decision 0103), which <vtr/web/https.hpp> includes:
// uefi_https.hpp's option_part<https>, which serves the set's handler on port 80 and on
// HTTPS. Like the other host_*.hpp, it names no NIC, so an image that runs
// option_services on an Intel NIC includes it directly.
#pragma once

#include <vtr/web_host/uefi_https.hpp>
