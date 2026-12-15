// The simulated host's part for web::h2 (decision 0108 item 14), which <vtr/web/h2.hpp>
// includes: nothing of its own, since the HTTPS part's server serves HTTP/2 when the set has
// web::h2 (host_https.hpp picks web_host::tls_versions<true>); it refuses a set without
// web::https.
#pragma once

#include <vtr/web_host/host_https.hpp>
#include <vtr/web_host/https_h2.hpp>

namespace vtr::web::sim_host {

// web::h2's part (the header comment).
template <class Context>
class option_part<h2, Context> {
public:
  static_assert(Context::template has<https>, "web::h2 needs web::https in the same set");
  explicit option_part(const Context&) noexcept {}
};

} // namespace vtr::web::sim_host
