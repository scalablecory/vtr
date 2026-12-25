// Fuzz target: what a DWC2 core reports at the end of a stage. The driver brings the
// register model up and starts a mix of transfers (a control read, a bulk IN, a bulk OUT, an
// interrupt IN); the input then supplies, per step, which channel halts and the HCINT and
// HCTSIZ values it halts with (hostile: counters that went up, sizes past the request, every
// error bit), and how many microframes passed. Whatever the core says, the driver may not
// commit more bytes than a lease holds, report more than the transfer asked for (a control
// read: wLength), or keep a mapping after shutdown. An input of whole nine-byte steps drives a
// host without split transactions; one with a byte after them, a host whose devices are behind
// a high-speed hub.
#include <cstdlib>
#include <vtr/coro/detached.hpp>
#include <vtr/dwc2/splits.hpp>
#include <vtr/dwc2/testing/sim_dwc2.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/usb/hub.hpp>

using namespace vtr;

namespace {
using dwc2::testing::sim_dwc2;
using plain = dwc2::host<sim_dwc2::space::bus_type, dwc2::testing::host_dma>;
using split = dwc2::host<dwc2::splits<sim_dwc2::space::bus_type>, dwc2::testing::host_dma>;
struct waiter : usb::transfer {
  bool done = false;
};
void mark(usb::transfer& t) noexcept { static_cast<waiter&>(t).done = true; }

// Channel c halts, if it runs, with `hcint` and HCTSIZ `tsiz`.
void halt(sim_dwc2& dev, unsigned c, std::uint32_t hcint, std::uint32_t tsiz) {
  if (!dev.enabled(c))
    return;
  dev.s.poke(dwc2::reg::channel(c, dwc2::reg::hctsiz), tsiz);
  dev.s.raise(dwc2::reg::channel(c, dwc2::reg::hcint), hcint | dwc2::bits::hcint_chhltd);
}

template <class Host>
void run(const std::uint8_t* data, std::size_t size) {
  dwc2::testing::host_dma dma;
  sim_dwc2 dev(dma);
  usb::testing::ecm_model fn;
  dev.attach(&fn);
  fixed_buffer_pool<2048, 4> pool;
  {
    Host drv;
    if (!drv.init(dev.bus(), dma))
      std::abort();
    drv.set_port_reset(true);
    drv.set_port_reset(false);
    if constexpr (Host::translates_transactions) {
      // A hub's port was reset: the device at address 0 is behind it from here on.
      usb::pipe hub = usb::control_pipe(1, 64, usb::speed::high);
      waiter reset;
      reset.p = &hub;
      reset.setup = usb::set_port_feature(2, usb::hub_feature::port_reset);
      reset.on_complete = &mark;
      drv.submit(reset);
      for (int i = 0; i < 3; ++i) {
        drv.poll();
        halt(dev, 0, dwc2::bits::hcint_xfercompl, 0);
      }
      if (!reset.done || !reset.status)
        std::abort();
    }
    usb::pipe ep0 = usb::control_pipe(0, 64, usb::speed::full);
    usb::pipe in{0, 2, usb::direction::in, usb::transfer_type::bulk, 64, 0, usb::speed::full};
    usb::pipe out{0, 2, usb::direction::out, usb::transfer_type::bulk, 64, 0, usb::speed::full};
    usb::pipe keys{0, 1,  usb::direction::in, usb::transfer_type::interrupt,
                   8, 10, usb::speed::full};
    waiter t[4];
    t[0].p = &ep0;
    t[0].setup = usb::get_descriptor(usb::descriptor::device, 0, 18);
    t[1].p = &in;
    t[2].p = &out;
    t[3].p = &keys;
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
      std::uint32_t hcint = 0, tsiz = 0;
      std::memcpy(&hcint, data + at + 1, 4);
      std::memcpy(&tsiz, data + at + 5, 4);
      halt(dev, data[at] % sim_dwc2::channels, hcint, tsiz);
      dev.microframe += data[at] / sim_dwc2::channels;
      dev.s.poke(dwc2::reg::hfnum::offset, dev.microframe & dwc2::bits::hfnum_mask);
      dev.s.raise(dwc2::reg::gintsts::offset, dwc2::bits::gintsts_sof);
      at += 9;
      drv.poll();
      // What each transfer asked for: the control read's wLength, the INs' whole packets of
      // the lease's room, the bulk OUT's 100 bytes.
      const std::size_t asked[4] = {18, 2048, 100, 2048};
      for (std::size_t i = 0; i < 4; ++i) {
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
}
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (size % 9 == 0)
    run<plain>(data, size);
  else
    run<split>(data, size);
  return 0;
}
