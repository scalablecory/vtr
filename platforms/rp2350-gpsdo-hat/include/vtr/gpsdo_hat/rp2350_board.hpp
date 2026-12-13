// The HAT's RP2350 as the firmware's board (firmware.hpp's hat_board), over hal/rp2350's
// drivers. The drivers are templates over a regs bus, and so is this board: `Buses`
// gives the bus for a block's base address, regs::mmio_bus on the chip (src/main.cpp)
// and the register models in a test (item F5). The pin map is
// hardware/gpsdo-hat/design/notes_mcu.md; the rules interfaces.md's "Firmware rules".
//
// Time: the coarse timebase of every window is timer0 counting clk_sys (150 MHz on the
// OCXO once XIN is switched), which the PIO shares: its captures are turned into timer
// counts by the timer's value at the state machines' enable.
//   - The GNSS PPS (GPIO 20): PIO0 SM0's edge capture, DMA'd into a ring; its window is
//     the two cycles before the sample, less the input synchroniser's two.
//   - The edge pickers (PICK_ARM, GPIO 23): armed by poll() every `arm_period` cycles;
//     each arm's window, for each picked input, is from the write before the arm to the
//     read after it, plus one period of the input and three cycles.
//   - The OCXO PPS (GPIO 21): PIO0 SM1's divider, a pulse every 150 000 000 cycles.
// The OCXO's power (GPIO 46) waits for the Pi (interfaces.md): may_power_ocxo() is true
// once the Pi has sent a byte on either channel. Once it is on, XIN moves to it
// (clocks::switch_reference through the ring oscillator, XIN_SEL on GPIO 28), and only
// then the PIO starts, so the PIO and the timer count the OCXO's cycles from the start.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

#include <vtr/gpsdo/capture.hpp>
#include <vtr/gpsdo_hat/config.hpp>
#include <vtr/regs/regs.hpp>
#include <vtr/rp2350/clocks.hpp>
#include <vtr/rp2350/dma.hpp>
#include <vtr/rp2350/gpio.hpp>
#include <vtr/rp2350/i2c.hpp>
#include <vtr/rp2350/pio.hpp>
#include <vtr/rp2350/pio_programs.hpp>
#include <vtr/rp2350/rp2350.hpp>
#include <vtr/rp2350/spi.hpp>
#include <vtr/rp2350/timer.hpp>
#include <vtr/rp2350/uart.hpp>
#include <vtr/serial_bus/serial_bus.hpp>

namespace vtr::gpsdo_hat {

namespace pin {
inline constexpr unsigned uart_sel = 2, gnss_reset = 6, tdc1_cs = 9, spi1_miso = 8, spi1_sck = 10,
                          spi1_mosi = 11, tdc2_cs = 12, dacc_cs = 13, dacf_cs = 14, tdc1_int = 15,
                          tdc2_int = 16, gnss_pps = 20, ocxo_pps = 21, ens_pps = 22, pick_arm = 23,
                          rstidx = 24, xin_sel = 28, led_status = 31, pi_mosi = 32, pi_cs = 33,
                          pi_sck = 34, pi_miso = 35, attn = 36, led_lock = 37, i2c_sda = 38,
                          i2c_scl = 39, ocxo_pwr_en = 46, gnss_pwr_en = 47;
}

// A byte ring for the UARTs and the Pi's SPI (the PL011's In and Out).
template <std::size_t N>
class byte_ring {
public:
  bool room() const noexcept { return n_ < N; }
  void put(std::uint8_t b) noexcept {
    if (n_ < N) {
      b_[(h_ + n_) % N] = b;
      ++n_;
    } else {
      ++lost_;
    }
  }
  void mark_break() noexcept {}
  bool get(std::uint8_t& b) noexcept {
    if (n_ == 0)
      return false;
    b = b_[h_];
    h_ = (h_ + 1) % N;
    --n_;
    return true;
  }
  bool waiting() const noexcept { return false; }
  [[nodiscard]] std::size_t size() const noexcept { return n_; }
  [[nodiscard]] std::uint64_t lost() const noexcept { return lost_; }

private:
  std::array<std::uint8_t, N> b_{};
  std::size_t h_ = 0, n_ = 0;
  std::uint64_t lost_ = 0;
};

// A queue of coarse windows for one input.
template <std::size_t N>
class window_queue {
public:
  void push(gpsdo::coarse_window w) noexcept {
    if (n_ == N) { // the oldest goes: a result for it would have come long ago
      h_ = (h_ + 1) % N;
      --n_;
      ++lost_;
    }
    q_[(h_ + n_) % N] = w;
    ++n_;
  }
  std::optional<gpsdo::coarse_window> pop() noexcept {
    if (n_ == 0)
      return std::nullopt;
    const gpsdo::coarse_window w = q_[h_];
    h_ = (h_ + 1) % N;
    --n_;
    return w;
  }
  std::size_t clear() noexcept {
    const std::size_t n = n_;
    h_ = n_ = 0;
    return n;
  }
  [[nodiscard]] std::uint64_t lost() const noexcept { return lost_; }

private:
  std::array<gpsdo::coarse_window, N> q_{};
  std::size_t h_ = 0, n_ = 0;
  std::uint64_t lost_ = 0;
};

// The chip's buses: regs::mmio_bus at each block's address.
struct mmio_buses {
  using bus = regs::mmio_bus<>;
  static bus at(std::uintptr_t base) noexcept { return bus(base); }
};

template <class Buses>
class rp2350_board {
  using B = typename Buses::bus;

public:
  using gpio_t = rp2350::gpio<B>;
  using cs_t = rp2350::gpio_chip_selects<B, 4>;
  using spi_master_t = rp2350::spi_master<B, cs_t>;
  using spi = serial_bus::spi_device<spi_master_t>;

private:
  // The blocks (declared first: the devices below point into them).
  firmware_config cfg_;
  rp2350::clocks<B> clocks_;
  rp2350::resets<B> resets_;
  rp2350::timer<B> timer_;
  gpio_t gpio_;
  spi_master_t spi1_;

public:
  // The drivers' short waits: timer0 counting clk_sys, busy-waited (bounded: the count
  // moves while clk_sys runs, and every wait the drivers make is at most a few ms).
  struct timer_delay {
    rp2350::timer<B>* t = nullptr;
    std::uint32_t cycles_per_us = 150;
    void wait_us(std::uint32_t us) noexcept {
      const std::uint64_t end = t->count() + std::uint64_t{us} * cycles_per_us;
      while (t->count() < end) {
      }
    }
  };
  using delay_type = timer_delay;
  using lines_t = rp2350::gpio_i2c_lines<B>;
  using i2c_master_t = rp2350::i2c_master<B, lines_t, timer_delay>;
  using i2c = serial_bus::i2c_device<i2c_master_t>;

  static constexpr std::uint32_t sys_hz = 150'000'000;
  static constexpr std::uint32_t arm_period = sys_hz / 100;       // 100 picker arms a second
  static constexpr std::uint64_t second_offset = sys_hz / 10 * 6; // end_second 0.6 s after

  explicit rp2350_board(const firmware_config& c) noexcept
      : cfg_(c), clocks_({Buses::at(rp2350::base::clocks), Buses::at(rp2350::base::xosc),
                          Buses::at(rp2350::base::pll_sys), Buses::at(rp2350::base::pll_usb),
                          Buses::at(rp2350::base::resets)}),
        resets_(Buses::at(rp2350::base::resets)), timer_(Buses::at(rp2350::base::timer0)),
        gpio_({Buses::at(rp2350::base::io_bank0), Buses::at(rp2350::base::pads_bank0),
               Buses::at(rp2350::base::sio)}),
        spi1_(Buses::at(rp2350::base::spi1), Buses::at(rp2350::base::resets),
              rp2350::block_reset::spi1,
              cs_t(gpio_, {static_cast<std::uint8_t>(pin::tdc1_cs),
                           static_cast<std::uint8_t>(pin::tdc2_cs),
                           static_cast<std::uint8_t>(pin::dacc_cs),
                           static_cast<std::uint8_t>(pin::dacf_cs)}),
              sys_hz),
        delay{&timer_, sys_hz / 1'000'000},
        i2c1_(Buses::at(rp2350::base::i2c1), Buses::at(rp2350::base::resets),
              rp2350::block_reset::i2c1,
              lines_t(gpio_, static_cast<std::uint8_t>(pin::i2c_sda),
                      static_cast<std::uint8_t>(pin::i2c_scl)),
              delay, sys_hz, 400'000),
        tdc1(spi1_, {0, rp2350::spi_mode::mode1, 20'000'000}),
        tdc2(spi1_, {1, rp2350::spi_mode::mode1, 20'000'000}),
        dac_coarse(spi1_, {2, rp2350::spi_mode::mode0, 20'000'000}),
        dac_fine(spi1_, {3, rp2350::spi_mode::mode0, 20'000'000}),
        sensor{i2c(i2c1_, 0x48), i2c(i2c1_, 0x49), i2c(i2c1_, 0x4A)}, switch_(gpio_),
        receiver_(Buses::at(rp2350::base::uart1)), pi_uart_(Buses::at(rp2350::base::uart0)),
        pi_spi_(Buses::at(rp2350::base::spi0)), dma_(Buses::at(rp2350::base::dma)),
        pio_(Buses::at(rp2350::base::pio0)) {}
  rp2350_board(const rp2350_board&) = delete;
  rp2350_board& operator=(const rp2350_board&) = delete;

  // Clocks on the TCXO (XIN's reset choice), the blocks out of reset, every pin set.
  // False if a block did not come up; the caller reports and resets.
  bool init() noexcept {
    using rp2350::block_reset;
    using rp2350::reset_bit;
    if (!clocks_.start(rp2350::plan_12mhz))
      return false;
    if (!resets_.release(reset_bit(block_reset::io_bank0) | reset_bit(block_reset::pads_bank0) |
                         reset_bit(block_reset::timer0) | reset_bit(block_reset::spi0) |
                         reset_bit(block_reset::spi1) | reset_bit(block_reset::i2c1) |
                         reset_bit(block_reset::uart0) | reset_bit(block_reset::uart1) |
                         reset_bit(block_reset::dma) | reset_bit(block_reset::pio0)))
      return false;
    timer_.set_source(rp2350::timer<B>::source::clk_sys);
    timer_.run_through_debug();
    // Outputs at their safe levels first: the OCXO off, the receiver powered, XIN on the
    // TCXO, RSTIDX and PICK_ARM low, ATTN low.
    bool ok = gpio_.output(pin::ocxo_pwr_en, false) && gpio_.output(pin::gnss_pwr_en, true) &&
              gpio_.output(pin::xin_sel, false) && gpio_.output(pin::rstidx, false) &&
              gpio_.output(pin::pick_arm, false) && gpio_.output(pin::attn, false) &&
              gpio_.output(pin::gnss_reset, false) && gpio_.output(pin::led_status, true) &&
              gpio_.output(pin::led_lock, false);
    ok = ok && gpio_.input(pin::tdc1_int, rp2350::pull::up) &&
         gpio_.input(pin::tdc2_int, rp2350::pull::up) &&
         gpio_.input(pin::gnss_pps, rp2350::pull::down);
    // SPI1: the chip selects deselected before the pins go to the block.
    ok = ok && cs_open() && gpio_.configure(pin::spi1_miso, rp2350::function::spi) &&
         gpio_.configure(pin::spi1_sck, rp2350::function::spi) &&
         gpio_.configure(pin::spi1_mosi, rp2350::function::spi);
    spi1_.open();
    ok = ok && i2c1_.open();
    // The receiver's UART behind its switch (UART_SEL low: the Pi's UART is ours), and the
    // Pi's UART.
    switch_.open();
    switch_.set_powered(true);
    ok = ok && rp2350::connect_uart(gpio_, rp2350::uart0_pins) && receiver_.open(sys_hz, 115'200) &&
         pi_uart_.open(sys_hz, 115'200);
    // The Pi's SPI: SPI0 as a slave, mode 0.
    ok = ok && gpio_.configure(pin::pi_mosi, rp2350::function::spi) &&
         gpio_.configure(pin::pi_cs, rp2350::function::spi) &&
         gpio_.configure(pin::pi_sck, rp2350::function::spi) &&
         gpio_.configure(pin::pi_miso, rp2350::function::spi);
    pi_spi_.open(rp2350::spi_mode::mode0);
    return ok;
  }

  // ---- hat_board ----
  delay_type delay;

private:
  i2c_master_t i2c1_;

public:
  spi tdc1, tdc2, dac_coarse, dac_fine;
  std::array<i2c, 3> sensor;

  std::optional<gpsdo::coarse_window> window(input in) noexcept {
    if (in == input::gnss_pps)
      take_captures();
    return windows_[static_cast<std::size_t>(in)].pop();
  }
  void clear_windows() noexcept {
    for (auto& q : windows_)
      discarded_ += q.clear();
  }
  std::int64_t release_rstidx() noexcept {
    gpio_.write(pin::rstidx, true);
    delay.wait_us(1);
    const std::uint64_t at = timer_.count();
    gpio_.write(pin::rstidx, false);
    // Index 0 starts one reference period after the release (DS000640 8.4.2).
    return static_cast<std::int64_t>(at) + cfg_.converter.coarse_per_ref;
  }
  bool tdc_interrupt(unsigned t) noexcept {
    return !gpio_.read(t == 1 ? pin::tdc1_int : pin::tdc2_int);
  }
  std::size_t receiver_read(std::span<std::uint8_t> out) noexcept {
    (void)receiver_.service(rx_, no_tx_);
    std::size_t n = 0;
    std::uint8_t b = 0;
    while (n < out.size() && rx_.get(b))
      out[n++] = b;
    if (n > 0)
      receiver_.room_again();
    return n;
  }
  void host_text(std::string_view s) noexcept {
    for (const char c : s)
      text_tx_.put(static_cast<std::uint8_t>(c));
    service_pi();
  }
  void host_frame(std::span<const std::byte> f) noexcept {
    for (const std::byte b : f)
      frame_tx_.put(static_cast<std::uint8_t>(b));
    gpio_.write(pin::attn, true); // the Pi clocks the frame out
    service_pi();
  }
  bool may_power_ocxo() const noexcept { return pi_seen_; }
  void ocxo_power(bool on) noexcept {
    gpio_.write(pin::ocxo_pwr_en, on);
    if (!on || pio_started_)
      return;
    delay.wait_us(20'000); // the OCXO's output starts within milliseconds of its supply
    const auto r =
        clocks_.switch_reference(rp2350::plan_10mhz, [this] { gpio_.write(pin::xin_sel, true); });
    xin_on_ocxo_ = r.has_value();
    start_pio();
  }

  // ---- the run loop's ----
  // Arms the pickers when due, and moves the Pi's bytes; call as often as possible.
  void poll() noexcept {
    const std::uint64_t now = timer_.count();
    if (pio_started_ && now >= next_arm_) {
      arm_pickers();
      next_arm_ += arm_period;
      if (next_arm_ <= now) // fell behind (a long service): skip, never burst
        next_arm_ = now + arm_period;
    }
    service_pi();
  }
  // Whether the second's end is due: 0.6 s after each OCXO PPS, by when the receiver's
  // sentences for the GNSS PPS have come.
  bool second_due() noexcept {
    const std::uint64_t now = timer_.count();
    if (!pio_started_) { // before the OCXO: once a second by the timer
      if (now < next_second_)
        return false;
      next_second_ = now + sys_hz;
      return true;
    }
    if (now < next_second_)
      return false;
    next_second_ += sys_hz;
    if (next_second_ <= now)
      next_second_ = now + sys_hz;
    return true;
  }
  void show_lock(bool locked) noexcept { gpio_.write(pin::led_lock, locked); }

  [[nodiscard]] bool xin_on_ocxo() const noexcept { return xin_on_ocxo_; }
  [[nodiscard]] std::uint64_t discarded() const noexcept { return discarded_; }

private:
  bool cs_open() noexcept {
    for (const unsigned p : {pin::tdc1_cs, pin::tdc2_cs, pin::dacc_cs, pin::dacf_cs})
      if (!gpio_.output(p, true))
        return false;
    return true;
  }

  // PIO0: SM0 the GNSS PPS's capture, SM1 the OCXO PPS's divider, enabled in one write;
  // the capture ring by DMA channel 2 (64 words, 256-byte aligned).
  void start_pio() noexcept {
    namespace pio = rp2350::pio;
    const pio::pulse_train pps{sys_hz, sys_hz / 10};
    bool ok = pio_.load(pio::edge_capture_program, 0).has_value() &&
              pio_.load(pio::pps_divider_program, 14).has_value() &&
              pio::edge_capture::setup(pio_, 0, 0, pin::gnss_pps).has_value() &&
              pio::pps_divider::setup(pio_, 1, 14, pin::ocxo_pps, pps).has_value();
    const auto addr = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(ring_.data()));
    ok =
        ok && ring_ctl_
                  .start(dma_, 2, static_cast<std::uint32_t>(rp2350::base::pio0) + pio::regs_::rxf0,
                         rp2350::dreq::pio0_rx(0), addr, 6)
                  .has_value();
    if (!ok)
      return;
    enabled_at_ = timer_.count();
    pio_.enable(0b011);
    pio_started_ = true;
    next_arm_ = enabled_at_ + arm_period / 2;
    next_second_ = enabled_at_ + second_offset;
  }

  void take_captures() noexcept {
    if (!pio_started_)
      return;
    auto v = ring_ctl_.pending(dma_);
    if (!v) {
      ring_ctl_.resync(dma_);
      ++capture_overruns_;
      return;
    }
    const std::uint64_t now = timer_.count() - enabled_at_;
    for (std::uint32_t i = 0; i < v->count; ++i) {
      const std::uint32_t word = ring_[(v->first + i) % ring_.size()];
      const std::uint64_t sample = rp2350::pio::edge_capture::resolve(word, now) + enabled_at_;
      const auto lat = rp2350::pio::edge_capture::resolution_cycles +
                       rp2350::pio::edge_capture::sync_latency_cycles;
      windows_[static_cast<std::size_t>(input::gnss_pps)].push(
          {static_cast<std::int64_t>(sample) - static_cast<std::int64_t>(lat),
           rp2350::pio::edge_capture::resolution_cycles});
    }
    ring_ctl_.consume(v->count);
  }

  // Every picker is cleared and armed together; each picked input's window runs from the
  // write before the arm to one input period and three cycles after the read behind it.
  void arm_pickers() noexcept {
    gpio_.write(pin::pick_arm, false);
    const std::uint64_t before = timer_.count();
    gpio_.write(pin::pick_arm, true);
    const std::uint64_t after = timer_.count();
    const auto span = static_cast<std::int64_t>(after - before) + 3;
    const auto at = static_cast<std::int64_t>(before);
    windows_[static_cast<std::size_t>(input::tcxo)].push(
        {at, span + static_cast<std::int64_t>(sys_hz / cfg_.tcxo_hz) + 1});
    windows_[static_cast<std::size_t>(input::clk_out)].push(
        {at, span + static_cast<std::int64_t>(sys_hz / cfg_.reference_hz)});
  }

  // The Pi's channels: text out on UART0, frames out on SPI0 (ATTN while any wait); any
  // byte in from the Pi means it has booted.
  void service_pi() noexcept {
    byte_ring<64> in;
    const auto e = pi_uart_.service(in, text_tx_);
    if (e.received > 0)
      pi_seen_ = true;
    std::uint8_t b = 0;
    while (pi_spi_.get(b))
      pi_seen_ = true;
    while (frame_tx_.size() > 0) {
      std::uint8_t v = 0;
      if (!frame_tx_.get(v))
        break;
      if (!pi_spi_.put(v)) {
        pending_ = v;
        has_pending_ = true;
        break;
      }
    }
    if (has_pending_ && pi_spi_.put(pending_))
      has_pending_ = false;
    if (frame_tx_.size() == 0 && !has_pending_)
      gpio_.write(pin::attn, false);
  }

  struct no_out {
    bool get(std::uint8_t&) noexcept { return false; }
    bool waiting() const noexcept { return false; }
  };

  rp2350::uart_switch<B> switch_;
  rp2350::uart<B> receiver_;
  rp2350::uart<B> pi_uart_;
  rp2350::spi_slave<B> pi_spi_;
  rp2350::dma<B> dma_;
  rp2350::pio::block<B> pio_;
  rp2350::fifo_ring ring_ctl_;
  alignas(256) std::array<std::uint32_t, 64> ring_{};
  std::array<window_queue<128>, input_count> windows_{};
  byte_ring<512> rx_;
  byte_ring<1024> text_tx_;
  byte_ring<2048> frame_tx_;
  no_out no_tx_;
  std::uint64_t enabled_at_ = 0, next_arm_ = 0, next_second_ = 0;
  std::uint64_t discarded_ = 0, capture_overruns_ = 0;
  std::uint8_t pending_ = 0;
  bool has_pending_ = false;
  bool pio_started_ = false, xin_on_ocxo_ = false, pi_seen_ = false;
};

} // namespace vtr::gpsdo_hat
