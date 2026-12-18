// web::metrics on the UEFI host (<vtr/web/metrics.hpp>, decision 0116 amendment A1): the
// option's part holds nothing; the service set (option_services,
// <vtr/web_host/uefi_services.hpp>) points the host view's metrics hook at its own
// `metrics_of`, which reads the server's, the router's, the HTTPS part's and the native
// stack's counters.
#pragma once

#include <vtr/web_host/uefi_services.hpp>

namespace vtr::web::uefi_host {

// web::metrics's part: nothing of its own (the header comment).
template <class Context>
class option_part<web::metrics, Context> {
public:
  explicit option_part(const Context& /*context*/) noexcept {}
};

} // namespace vtr::web::uefi_host
