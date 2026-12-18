// web::metrics on the Linux host (<vtr/web/metrics.hpp>, decision 0116 amendment A1): the
// run (<vtr/web/app.hpp>, linux_host::metrics_source) points the host view's metrics hook at
// the server's and the router's counters, and the handshakes' with web::https; the kernel
// owns the TCP/IP counters, so the document has no `ip` or `tcp`. No part of its own.
#pragma once

#include <vtr/web/app.hpp>
