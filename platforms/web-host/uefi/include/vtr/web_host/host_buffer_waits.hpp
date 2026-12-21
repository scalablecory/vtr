// The UEFI host's part for web::buffer_waits (decision 0123), which
// <vtr/web/buffer_waits.hpp> includes: the buffers the service set or its HTTPS part serves
// from (<vtr/web_host/uefi_services.hpp>), of the host's sizes. The host's own conn_pool()
// and resp_pool() then serve no HTTP connection.
#pragma once

#include <vtr/web_host/buffer_waits_option.hpp>
#include <vtr/web_host/uefi.hpp>
#include <vtr/web_host/uefi_services.hpp>

namespace vtr::web::uefi_host {

// The buffers of the set over `Context` (<vtr/web_host/uefi_services.hpp>); they live as
// the image.
template <class Pages, class Context>
class option_part<buffer_waits<Pages>, Context> {
public:
  using buffers_type = typename buffer_waits<Pages>::buffers_type;
  explicit option_part(const Context& context) noexcept
      : buffers_(context.running.ex, conn_buffer_bytes, resp_buffer_bytes,
                 context.template option<buffer_waits<Pages>>().connection_pages,
                 context.template option<buffer_waits<Pages>>().response_pages) {}
  [[nodiscard]] buffers_type& buffers() noexcept { return buffers_; }

private:
  buffers_type buffers_;
};

} // namespace vtr::web::uefi_host
