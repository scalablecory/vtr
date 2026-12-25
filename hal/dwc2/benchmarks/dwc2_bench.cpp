// The driver's cost per transfer: a bulk OUT of one 1514-byte frame and a bulk IN of one,
// over the register model (whose own packet stepping is part of the time: this measures
// the driver plus a model, a ceiling, not a board's number), and the stage programming
// alone (a zero-length OUT, one packet).
#include <vtr/bench/bench.hpp>
#include <vtr/dwc2/testing/sim_dwc2.hpp>
#include <vtr/pools/buffer_pool.hpp>

using namespace vtr;

namespace {
using driver = dwc2::host<dwc2::testing::sim_dwc2::space::bus_type, dwc2::testing::host_dma>;
struct waiter : usb::transfer {
  bool done = false;
};
void mark(usb::transfer& t) noexcept { static_cast<waiter&>(t).done = true; }

struct rig {
  dwc2::testing::host_dma dma;
  dwc2::testing::sim_dwc2 dev{dma};
  usb::testing::ecm_model fn;
  driver hc;
  fixed_buffer_pool<2048, 4> pool;
  usb::pipe in{0, 2, usb::direction::in, usb::transfer_type::bulk, 64, 0, usb::speed::full};
  usb::pipe out{0, 2, usb::direction::out, usb::transfer_type::bulk, 64, 0, usb::speed::full};
  rig() {
    dev.attach(&fn);
    (void)hc.init(dev.bus(), dma);
    hc.set_port_reset(true);
    hc.set_port_reset(false);
    fn.configuration = 2;
    fn.alternates[1] = 1; // configured, data interface on: what ecm_device::start does
  }
  ~rig() { hc.shutdown(); }
  void run(waiter& w) {
    w.done = false;
    w.on_complete = &mark;
    hc.submit(w);
    while (!w.done) {
      dev.step();
      hc.poll();
    }
  }
};
} // namespace

BENCHMARK("dwc2: 1514-byte frame out and in (driver and model)", n) {
  rig r;
  waiter w;
  for (std::uint64_t i = 0; i < n; ++i) {
    w.p = &r.out;
    w.buffer = r.pool.try_acquire();
    w.buffer.append(1514);
    r.run(w);
    r.fn.from_host.clear();
    r.fn.to_host.push_back(usb::testing::bytes(1514, std::byte{1}));
    w.p = &r.in;
    w.buffer = r.pool.try_acquire();
    r.run(w);
    bench::do_not_optimize(w.status);
    w.buffer.reset();
  }
}

BENCHMARK("dwc2: zero-length OUT stage", n) {
  rig r;
  waiter w;
  std::byte zero[8]{};
  for (std::uint64_t i = 0; i < n; ++i) {
    w.p = &r.out;
    w.buffer = lease::borrow(zero);
    r.run(w);
    r.fn.from_host.clear();
    bench::do_not_optimize(w.status);
  }
}

VTR_BENCH_MAIN
