// The drivers compiled for the Cortex-M33 by the constrained profile's compiler, each
// over the chip's fixed block addresses (decision 0038's 32-bit rules: uint32_t is
// unsigned long, no __int128, no 64-bit atomics). Nothing calls these; the object exists
// so a driver that does not compile for the target fails the build.
#include <cstdint>
#include <vtr/pwm/say.hpp>
#include <vtr/regs/regs.hpp>
#include <vtr/rp2350/clocks.hpp>
#include <vtr/rp2350/dma.hpp>
#include <vtr/rp2350/gpio.hpp>
#include <vtr/rp2350/i2c.hpp>
#include <vtr/rp2350/i2s.hpp>
#include <vtr/rp2350/pio.hpp>
#include <vtr/rp2350/pio_programs.hpp>
#include <vtr/rp2350/pwm.hpp>
#include <vtr/rp2350/rp2350.hpp>
#include <vtr/rp2350/spi.hpp>
#include <vtr/rp2350/timer.hpp>
#include <vtr/rp2350/uart.hpp>
#include <vtr/rp2350/usb_device.hpp>
#include <vtr/rp2350/watchdog.hpp>

namespace rp = vtr::rp2350;
using vtr::regs::mmio_bus;

bool rp2350_probe_clocks();
unsigned long long rp2350_probe_timer();
bool rp2350_probe_pio();
bool rp2350_probe_spi();
bool rp2350_probe_i2c();
bool rp2350_probe_uart();
bool rp2350_probe_dma();
bool rp2350_probe_pwm();
bool rp2350_probe_watchdog();
bool rp2350_probe_i2s();
bool rp2350_probe_usb_device();

// The controller's end of a cable, with one text endpoint.
bool rp2350_probe_usb_device() {
  rp::usb_controller<mmio_bus<>> cable{mmio_bus<>(rp::base::usb), mmio_bus<>(rp::base::usb_memory)};
  static_assert(vtr::usb_device::device_controller<decltype(cable)>);
  cable.start();
  cable.connect(true);
  cable.open(0x82, vtr::usb::transfer_type::bulk);
  cable.send(0x82, {});
  const auto e = cable.next_event();
  return cable.revoke(0x82) && e.what == vtr::usb_device::happened::none;
}

// Slice 0, whose output A is GPIO 16. No waveform is applied here: that takes a task.
bool rp2350_probe_pwm() {
  rp::pwm_slice<mmio_bus<>> slice(mmio_bus<>(rp::base::pwm), 0, 150'000'000);
  auto pin = slice.attach(rp::pwm_output_of(16));
  if (!pin || !pin->quantize(vtr::pwm::duty(25'000, 0.3)))
    return false;
  const bool resumed = slice.poll();
  slice.stop();
  return !resumed && !pin->current().enabled;
}

// Sound at GPIO 20 with its clocks at 18 and 19. No write is made here: that takes a task.
namespace {
struct own_addresses {
  std::uint32_t operator()(const void* memory, std::size_t) const noexcept {
    return static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(memory));
  }
};
} // namespace
bool rp2350_probe_i2s() {
  rp::pio::block<mmio_bus<>> pio{mmio_bus<>(rp::base::pio0)};
  rp::dma<mmio_bus<>> copies{mmio_bus<>(rp::base::dma)};
  rp::i2s_transmitter<mmio_bus<>, own_addresses> sound(
      pio, copies, {}, {.sys_hz = 150'000'000, .data_pin = 20, .clock_pin = 18});
  auto port = sound.open({});
  if (!port)
    return false;
  auto write = port->write(vtr::lease{});
  const bool polled = sound.poll();
  port->stop();
  return write.await_ready() || polled || sound.gaps() != 0;
}

bool rp2350_probe_watchdog() {
  rp::watchdog<mmio_bus<>> dog{mmio_bus<>(rp::base::watchdog), mmio_bus<>(rp::base::psm),
                               mmio_bus<>(rp::base::ticks)};
  if (!dog.prepare(12) || !dog.start(1'000'000))
    return false;
  dog.stop();
  return dog.started_the_chip();
}

// The edge captures (PIO0 SM0's RX FIFO) into a ring by DMA channel 2, and a TDC frame
// by channels 0 and 1.
alignas(64) static std::uint32_t capture_ring[16];
static std::uint8_t tdc_tx[4], tdc_rx[4];
bool rp2350_probe_dma() {
  rp::dma<mmio_bus<>> d{mmio_bus<>(rp::base::dma)};
  rp::fifo_ring ring;
  const auto addr = [](const void* p) {
    return static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(p));
  };
  if (!ring.start(d, 2, static_cast<std::uint32_t>(rp::base::pio0) + rp::pio::regs_::rxf0,
                  rp::dreq::pio0_rx(0), addr(capture_ring), 4))
    return false;
  rp::gpio<mmio_bus<>> g({mmio_bus<>(rp::base::io_bank0), mmio_bus<>(rp::base::pads_bank0),
                          mmio_bus<>(rp::base::sio)});
  using cs_t = rp::gpio_chip_selects<mmio_bus<>, 4>;
  cs_t cs(g, {9, 12, 13, 14});
  rp::spi_master<mmio_bus<>, cs_t> m(mmio_bus<>(rp::base::spi1), mmio_bus<>(rp::base::resets),
                                     rp::block_reset::spi1, cs, 150'000'000);
  if (!m.open())
    return false;
  const decltype(m)::dma_channels ch{0, 1,
                                     static_cast<std::uint32_t>(rp::base::spi1) + rp::spi_regs::dr};
  if (!m.start_exchange({1, rp::spi_mode::mode1, 20'000'000}, d, ch, addr(tdc_tx), addr(tdc_rx), 4))
    return false;
  auto r = m.poll_exchange(d);
  while (r && !*r)
    r = m.poll_exchange(d);
  auto p = ring.pending(d);
  return r.has_value() && p.has_value();
}

// UART1 to the receiver behind its switch, UART0 to the Pi.
bool rp2350_probe_uart() {
  rp::gpio<mmio_bus<>> g({mmio_bus<>(rp::base::io_bank0), mmio_bus<>(rp::base::pads_bank0),
                          mmio_bus<>(rp::base::sio)});
  rp::uart_switch<mmio_bus<>> sw(g);
  sw.open();
  sw.set_powered(true);
  rp::uart<mmio_bus<>> receiver{mmio_bus<>(rp::base::uart1)};
  rp::uart<mmio_bus<>> pi{mmio_bus<>(rp::base::uart0)};
  if (!rp::connect_uart(g, rp::uart0_pins) || !receiver.open(150'000'000, 115'200) ||
      !pi.open(150'000'000, 115'200))
    return false;
  return receiver.put('$') && pi.put('>');
}

bool rp2350_probe_clocks() {
  rp::clocks c(rp::mapped_chip{});
  if (!c.start(rp::plan_12mhz))
    return false;
  rp::gpio<mmio_bus<>> g({mmio_bus<>(rp::base::io_bank0), mmio_bus<>(rp::base::pads_bank0),
                          mmio_bus<>(rp::base::sio)});
  g.output(28, false);
  return c.switch_reference(rp::plan_10mhz, [&] { g.write(28, true); }).has_value();
}

unsigned long long rp2350_probe_timer() {
  rp::timer<mmio_bus<>> t{mmio_bus<>(rp::base::timer0)};
  t.set_source(rp::timer<mmio_bus<>>::source::clk_sys);
  (void)t.arm(0, static_cast<std::uint32_t>(t.count() + 1000));
  return t.count();
}

// The measurement core's PIO set-up: capture on GPIO 20, OCXO PPS on 21, ensemble PPS on
// 22 (the block's numbering with GPIOBASE 0), the three started in one write.
bool rp2350_probe_pio() {
  namespace pio = rp::pio;
  pio::block<mmio_bus<>> b{mmio_bus<>(rp::base::pio0)};
  const pio::pulse_train pps{150'000'000, 15'000'000};
  if (!b.load(pio::edge_capture_program, 0) || !b.load(pio::pps_divider_program, 14) ||
      !b.load(pio::pps_placer_program, 20))
    return false;
  if (!pio::edge_capture::setup(b, 0, 0, 20) || !pio::pps_divider::setup(b, 1, 14, 21, pps) ||
      !pio::pps_placer::setup(b, 2, 20, 22, pps))
    return false;
  b.enable(0b111);
  return pio::pps_placer::place(b, 2, pps, -3);
}

// SPI1 to the TDCs with chip selects on GPIO 9, 12, 13, 14; SPI0 as the Pi's device.
bool rp2350_probe_spi() {
  rp::gpio<mmio_bus<>> g({mmio_bus<>(rp::base::io_bank0), mmio_bus<>(rp::base::pads_bank0),
                          mmio_bus<>(rp::base::sio)});
  using cs_t = rp::gpio_chip_selects<mmio_bus<>, 4>;
  cs_t cs(g, {9, 12, 13, 14});
  if (!cs.open())
    return false;
  rp::spi_master<mmio_bus<>, cs_t> m(mmio_bus<>(rp::base::spi1), mmio_bus<>(rp::base::resets),
                                     rp::block_reset::spi1, cs, 150'000'000);
  if (!m.open())
    return false;
  const std::uint8_t w[2] = {0x81, 0x00};
  std::uint8_t r[3] = {};
  if (!m.transfer({1, rp::spi_mode::mode1, 20'000'000}, w, r))
    return false;
  rp::spi_slave<mmio_bus<>> s{mmio_bus<>(rp::base::spi0)};
  s.open(rp::spi_mode::mode0);
  return s.put(r[0]);
}

namespace {
struct timer_delay {
  rp::timer<mmio_bus<>>* t;
  void wait_us(std::uint32_t us) noexcept {
    const auto end = t->count() + us;
    while (t->count() < end) {
    }
  }
};
} // namespace

// I2C1 on GPIO 38 (SDA) and 39 (SCL): a TMP117's temperature.
bool rp2350_probe_i2c() {
  rp::gpio<mmio_bus<>> g({mmio_bus<>(rp::base::io_bank0), mmio_bus<>(rp::base::pads_bank0),
                          mmio_bus<>(rp::base::sio)});
  rp::timer<mmio_bus<>> t{mmio_bus<>(rp::base::timer0)};
  using lines_t = rp::gpio_i2c_lines<mmio_bus<>>;
  rp::i2c_master<mmio_bus<>, lines_t, timer_delay> i2c(
      mmio_bus<>(rp::base::i2c1), mmio_bus<>(rp::base::resets), rp::block_reset::i2c1,
      lines_t(g, 38, 39), timer_delay{&t}, 150'000'000, 400'000);
  if (!i2c.open())
    return false;
  const std::uint8_t ptr[1] = {0x00};
  std::uint8_t temp[2] = {};
  return i2c.write_read(0x48, ptr, temp).has_value();
}
