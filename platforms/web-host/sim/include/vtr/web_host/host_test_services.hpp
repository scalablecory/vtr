// The simulated host's part for web::test_services (decision 0104), which
// <vtr/web/test_services.hpp> includes: discard and chargen
// (<vtr/web_host/native_test_services.hpp>) on the environment's stack, their buffers from
// the set's connection pool.
#pragma once

#include <vtr/web/app.hpp>
#include <vtr/web_host/native_test_services.hpp>
#include <vtr/web_host/options.hpp>

namespace vtr::web::sim_host {

// The test services' part of the set over `Context` (<vtr/web/app.hpp>).
template <class Context>
class option_part<test_services, Context>
    : public web_host::native_test_services<alloc::default_pool> {
public:
  explicit option_part(const Context& context)
      : web_host::native_test_services<alloc::default_pool>(
            *context.env.stack, *context.env.ex, context.conn_pool, vtr::default_frames) {}

  // Both services until `stop`, then their listeners closed: the environment, which owns
  // this, goes after the simulated stack.
  vtr::task<void> run(io::cancel_token stop) {
    co_await web_host::native_test_services<alloc::default_pool>::run(stop);
    close();
  }
};

} // namespace vtr::web::sim_host
