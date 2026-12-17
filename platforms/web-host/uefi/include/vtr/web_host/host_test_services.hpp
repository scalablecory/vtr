// The UEFI host's part for web::test_services (decision 0104), which
// <vtr/web/test_services.hpp> includes: discard and chargen
// (<vtr/web_host/native_test_services.hpp>) on the machine, their buffers from the host's
// connection pool; on a NIC that segments (virtio-net), the stack's segmentation pool for
// their bulk sends.
#pragma once

#include <vtr/io/concepts.hpp>
#include <vtr/web_host/native_test_services.hpp>
#include <vtr/web_host/options.hpp>
#include <vtr/web_host/uefi.hpp>
#include <vtr/web_host/uefi_services.hpp>

namespace vtr::web::uefi_host {

// Gives `st` frames for segmentation offload (HOST_TSO4/6): up to 64 KiB of segments each,
// cut by the device, used when it negotiated segmentation. Only an image whose NIC `Nic`
// segments and that serves the bulk services pays for the pool's code; its frames come from
// the system pages as the sends take them (decision 0113 item 7).
template <class Nic>
void use_segmentation(net::stack& st) noexcept {
  if constexpr (io::segmenting_packet_device<typename Nic::device>) {
    static paged_buffer_pool<> tso_pool{65536};
    st.use_segmentation(tso_pool);
  } else {
    (void)st;
  }
}

// The test services' part of a service set over `Context` (<vtr/web_host/uefi_services.hpp>).
template <class Context>
class option_part<test_services, Context>
    : public web_host::native_test_services<typename Context::frames_type> {
public:
  explicit option_part(const Context& context)
      : web_host::native_test_services<typename Context::frames_type>(
            context.running.stack, context.running.ex, conn_pool(), context.frames) {
    use_segmentation<typename Context::nic_type>(context.running.stack);
  }
};

} // namespace vtr::web::uefi_host
