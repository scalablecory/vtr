// web::metrics on the simulated host (<vtr/web/metrics.hpp>, decision 0116 amendment A1):
// the option's part holds nothing; the bundle (<vtr/web/app.hpp>) points the host view's
// metrics hook at its own `metrics_of`, which reads the server's, the router's, the HTTPS
// part's and the simulated stack's counters.
#pragma once

#include <vtr/web/app.hpp>

namespace vtr::web::sim_host {

// web::metrics's part: nothing of its own (the header comment).
template <class Context>
class option_part<web::metrics, Context> {
public:
  explicit option_part(const Context& /*context*/) noexcept {}
};

} // namespace vtr::web::sim_host
