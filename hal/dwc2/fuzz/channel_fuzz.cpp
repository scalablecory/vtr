// Fuzz target: what a DWC2 core reports at the end of a stage. The driver brings the
// register model up and starts a mix of transfers (a control read, a bulk IN, a bulk OUT);
// the input then supplies, per step, which channel halts and the HCINT and HCTSIZ values
// it halts with (hostile: counters that went up, sizes past the request, every error bit).
// Whatever the core says, the driver may not commit more bytes than a lease holds, report
// more than the transfer asked for (a control read: wLength), or keep a mapping after
// shutdown.
#include "sim_dwc2.hpp"

#include <cstdlib>
#include <vtr/coro/detached.hpp>
#include <vtr/pools/buffer_pool.hpp>

using namespace vtr;

namespace {
using drv_t = dwc2::host<dwc2::testing::sim_dwc2::space::bus_type, dwc2::testing::host_dma>;
struct waiter : usb::transfer {
  bool done = false;
};
void mark(usb::transfer& t) noexcept { static_cast<waiter&>(t).done = true; }
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  dwc2::testing::host_dma dma;
  dwc2::testing::sim_dwc2 dev(dma);
  usb::testing::ecm_model fn;
  dev.attach(&fn);
  fixed_buffer_pool<2048, 4> pool;
  {
    drv_t drv;
    if (!drv.init(dev.bus(), dma))
      std::abort();
    drv.set_port_reset(true);
    drv.set_port_reset(false);
    usb::pipe ep0 = usb::control_pipe(0, 64, usb::speed::full);
    usb::pipe in{0, 2, usb::direction::in, usb::transfer_type::bulk, 64, 0, usb::speed::full};
    usb::pipe out{0, 2, usb::direction::out, usb::transfer_type::bulk, 64, 0, usb::speed::full};
    waiter t[3];
    t[0].p = &ep0;
    t[0].setup = usb::get_descriptor(usb::descriptor::device, 0, 18);
    t[1].p = &in;
    t[2].p = &out;
    for (auto& w : t) {
      w.buffer = pool.try_acquire();
      w.on_complete = &mark;
    }
    t[2].buffer.append(100);
    for (auto& w : t)
      drv.submit(w);
    drv.poll();
    std::size_t at = 0;
    while (at + 9 <= size) {
      const unsigned c = data[at] % dwc2::testing::sim_dwc2::channels;
      std::uint32_t hcint = 0, tsiz = 0;
      std::memcpy(&hcint, data + at + 1, 4);
      std::memcpy(&tsiz, data + at + 5, 4);
      at += 9;
      if (dev.enabled(c)) {
        dev.s.poke(dwc2::reg::channel(c, dwc2::reg::hctsiz), tsiz);
        dev.s.raise(dwc2::reg::channel(c, dwc2::reg::hcint), hcint | dwc2::bits::hcint_chhltd);
      }
      drv.poll();
      // What each transfer asked for: the control read's wLength, the bulk IN's whole
      // packets of the lease's room, the bulk OUT's 100 bytes.
      const std::size_t asked[3] = {18, 2048, 100};
      for (std::size_t i = 0; i < 3; ++i) {
        const waiter& w = t[i];
        if (!w.done)
          continue;
        if (w.buffer.size() > w.buffer.capacity())
          std::abort();
        if (w.status && *w.status > asked[i])
          std::abort();
        if (i == 0 && w.status && w.buffer.size() != *w.status)
          std::abort(); // a control read commits what it reports
      }
    }
    drv.shutdown();
    for (auto& w : t)
      if (!w.done)
        std::abort(); // shutdown completes everything
  }
  if (dma.live != 0)
    std::abort();
  return 0;
}
