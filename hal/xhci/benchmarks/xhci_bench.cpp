// The driver's cost per transfer: a bulk OUT of one 1514-byte frame and a bulk IN of one
// on a high-speed device, over the register model (whose own TRB walking is part of the
// time: this measures the driver plus a model, a ceiling, not a board's number), and a
// zero-length OUT (one TRB, the TD programming and event alone).
#include <vtr/bench/bench.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/xhci/testing/sim_xhci.hpp>
#include <vtr/xhci/xhci.hpp>

using namespace vtr;

namespace {
using driver = xhci::host<xhci::testing::sim_xhci::bus_type, xhci::testing::host_dma>;
struct waiter : usb::transfer {
  bool done = false;
};
void mark(usb::transfer& t) noexcept { static_cast<waiter&>(t).done = true; }
struct ticking {
  time::instant t{};
  time::instant now() noexcept {
    t = t + time::microseconds(1);
    return t;
  }
};
usb::testing::ecm_model::options high() {
  usb::testing::ecm_model::options o;
  o.bulk_packet = 512;
  return o;
}

struct rig {
  xhci::testing::host_dma dma;
  xhci::testing::sim_xhci dev{dma};
  usb::testing::ecm_model fn{high()};
  ticking clock;
  driver hc;
  fixed_buffer_pool<2048, 4> pool;
  usb::pipe ep0 = usb::control_pipe(0, 64, usb::speed::high);
  usb::pipe in{1, 2, usb::direction::in, usb::transfer_type::bulk, 512, 0, usb::speed::high};
  usb::pipe out{1, 2, usb::direction::out, usb::transfer_type::bulk, 512, 0, usb::speed::high};
  rig() {
    fn.speed = usb::speed::high;
    dev.attach(5, &fn);
    (void)hc.init(dev.bus(), xhci::testing::sim_xhci::window, dma, time::clock_ref(clock));
    hc.set_port_reset(5, true);
    dev.step();
    waiter w;
    w.p = &ep0;
    w.setup = usb::get_descriptor(usb::descriptor::device, 0, 8);
    w.buffer = pool.try_acquire();
    run(w);
    w.setup = usb::set_address(1);
    w.buffer = pool.try_acquire();
    run(w);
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

BENCHMARK("xhci: 1514-byte frame out and in (driver and model)", n) {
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

BENCHMARK("xhci: zero-length OUT TD", n) {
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
