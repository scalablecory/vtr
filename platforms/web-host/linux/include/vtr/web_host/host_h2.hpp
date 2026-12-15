// The Linux host's part for web::h2 (decision 0108 item 14), which <vtr/web/h2.hpp>
// includes: nothing of its own, since `run` picks the secure server with HTTP/2
// (host_https.hpp's server_for<true, true>) when the set has web::h2 beside web::https.
#pragma once

#include <vtr/web_host/host_https.hpp>
#include <vtr/web_host/https_h2.hpp>
