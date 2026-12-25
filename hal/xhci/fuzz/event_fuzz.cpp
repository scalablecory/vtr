// Fuzz target: the event ring. The driver brings the register model up with a high-speed
// ECM function on a USB 2 port, resets the port and starts a control read at address 0
// (Enable Slot, Address Device), then a mix of transfers; the input then supplies event
// TRBs the controller writes into the ring between the model's own (hostile: any type,
// completion code, slot, endpoint, residue and pointer; a pointer may be aimed at the
// TRB an endpoint is working on, or near it). Each event TRB also goes through
// parse_event alone. Whatever the ring says, the driver may not commit more bytes than a
// lease holds, report more than a transfer asked for, complete a transfer twice, or keep a
// mapping after shutdown.
//
// Input: records of 18 bytes: an op byte (bit 0: step the model first; bit 1: aim the
// pointer at an endpoint's dequeue pointer, bits 2-7 its offset in TRBs, signed), a DCI
// byte for the aim, and the 16-byte TRB.
#include <cstdlib>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/xhci/testing/sim_xhci.hpp>
#include <vtr/xhci/xhci.hpp>

using namespace vtr;

namespace {
using sim = xhci::testing::sim_xhci;
using drv_t = xhci::host<sim::bus_type, xhci::testing::host_dma>;
struct ticking_clock {
  time::instant t{};
  time::instant now() noexcept {
    t = t + time::microseconds(100);
    return t;
  }
};
struct waiter : usb::transfer {
  int done = 0;
};
void mark(usb::transfer& t) noexcept { ++static_cast<waiter&>(t).done; }
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  for (std::size_t at = 0; at + 18 <= size; at += 18) {
    xhci::trb t;
    std::memcpy(&t, data + at + 2, 16);
    (void)xhci::parse_event(t);
  }
  xhci::testing::host_dma dma;
  sim dev(dma);
  usb::testing::ecm_model fn([] {
    usb::testing::ecm_model::options o;
    o.bulk_packet = 512;
    return o;
  }());
  fn.speed = usb::speed::high;
  fn.device_descriptor[7] = std::byte{64};
  dev.attach(5, &fn);
  fixed_buffer_pool<2048, 5> pool; // two setup requests and three in flight
  ticking_clock clock;
  {
    drv_t drv;
    if (!drv.init(dev.bus(), sim::window, dma, time::clock_ref(clock)))
      std::abort();
    drv.set_port_reset(5, true);
    dev.step();
    drv.poll();
    usb::pipe ep0 = usb::control_pipe(0, 64, usb::speed::high);
    waiter c;
    c.p = &ep0;
    c.setup = usb::get_descriptor(usb::descriptor::device, 0, 18);
    c.buffer = pool.try_acquire();
    c.on_complete = &mark;
    drv.submit(c);
    for (int i = 0; i < 20 && !c.done; ++i) {
      dev.step();
      drv.poll();
    }
    // SET_ADDRESS (Address Device), then bulk transfers on the ECM endpoints.
    waiter a;
    a.p = &ep0;
    a.setup = usb::set_address(1);
    a.buffer = pool.try_acquire();
    a.on_complete = &mark;
    drv.submit(a);
    for (int i = 0; i < 20 && !a.done; ++i) {
      dev.step();
      drv.poll();
    }
    usb::pipe ep0a = usb::control_pipe(1, 64, usb::speed::high);
    usb::pipe in{1, 2, usb::direction::in, usb::transfer_type::bulk, 512, 0, usb::speed::high};
    usb::pipe out{1, 2, usb::direction::out, usb::transfer_type::bulk, 512, 0, usb::speed::high};
    waiter t[3];
    t[0].p = &ep0a;
    t[0].setup = usb::get_descriptor(usb::descriptor::configuration, 1, 255);
    t[1].p = &in;
    t[2].p = &out;
    for (auto& w : t) {
      w.buffer = pool.try_acquire();
      w.on_complete = &mark;
    }
    t[2].buffer.append(1000);
    for (auto& w : t)
      drv.submit(w);
    drv.poll();
    const std::uint8_t slot = drv.slot_of(1);
    for (std::size_t at = 0; at + 18 <= size; at += 18) {
      const std::uint8_t op = data[at];
      xhci::trb e;
      std::memcpy(&e, data + at + 2, 16);
      if (op & 1)
        dev.step();
      if (op & 2) {
        const unsigned dci = data[at + 1] % 32;
        const int off = static_cast<std::int8_t>(op) >> 2;
        e.parameter = dev.dequeue(slot, dci) + static_cast<std::uint64_t>(std::int64_t{off} * 16);
      }
      dev.inject(e);
      drv.poll();
      const std::size_t asked[3] = {255, 2048, 1000};
      for (std::size_t i = 0; i < 3; ++i) {
        const waiter& w = t[i];
        if (w.done > 1)
          std::abort();
        if (!w.done)
          continue;
        if (w.buffer.size() > w.buffer.capacity())
          std::abort();
        if (w.status && *w.status > asked[i])
          std::abort();
      }
    }
    drv.shutdown();
    for (auto& w : t)
      if (w.done != 1)
        std::abort();
  }
  if (dma.live() != 0 || dma.mismatched != 0)
    std::abort();
  return 0;
}
