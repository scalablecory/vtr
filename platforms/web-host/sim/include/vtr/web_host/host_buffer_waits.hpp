// The simulated host's part for web::buffer_waits (decision 0123), which
// <vtr/web/buffer_waits.hpp> includes: the buffers the bundle (<vtr/web/app.hpp>) or the
// HTTPS part serves from, of the sizes the bundle's own pools have.
#pragma once

#include <vtr/web/app.hpp>
#include <vtr/web_host/buffer_waits_option.hpp>

namespace vtr::web::sim_host {

// The buffers of the set over `Context` (<vtr/web/app.hpp>); they live with the bundle.
template <class Pages, class Context>
class option_part<buffer_waits<Pages>, Context> {
public:
  using buffers_type = typename buffer_waits<Pages>::buffers_type;
  explicit option_part(const Context& context) noexcept
      : buffers_(*context.env.ex, 16384, 4096,
                 context.template option<buffer_waits<Pages>>().connection_pages,
                 context.template option<buffer_waits<Pages>>().response_pages) {}
  [[nodiscard]] buffers_type& buffers() noexcept { return buffers_; }

private:
  buffers_type buffers_;
};

} // namespace vtr::web::sim_host
