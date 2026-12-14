// The designware controllers over hostile status registers: every read of IC_RAW_INTR_STAT,
// IC_TX_ABRT_SOURCE, IC_ENABLE_STATUS, the FIFO levels and IC_DATA_CMD (I²C), of RISR,
// RXFLR, TXFLR, SR and DR (SPI), or of ISR, ROR, TOR, LRBR and RRBR (I²S), and every read of
// the I²C recovery lines, comes from the input, all ones included. The identification
// registers answer as a sound block, so start succeeds. Input: byte 0 picks the controller
// (bit 4: I²S, else bit 0: SPI), the message (bits 1 to 2: for I²S a write, a read, both at
// once, or a write in the target role) and whether it runs by interrupt (bit 3); then one
// little-endian dword per hostile read (designware_seeds.py writes seeds). Checked: the
// operations complete within one second of virtual time (their bounds hold whatever the
// registers say), with no more bytes moved than they have, and the controller is idle after.
#include <cstdint>
#include <cstdlib>
#include <span>
#include <utility>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/designware/i2c.hpp>
#include <vtr/designware/i2s.hpp>
#include <vtr/designware/ssi.hpp>
#include <vtr/designware/testing/drive.hpp>
#include <vtr/designware/testing/vclock.hpp>
#include <vtr/pools/buffer_pool.hpp>

namespace {

using vtr::designware::testing::vclock;
namespace dw = vtr::designware;

// The input, a dword at a time (zeros once it runs out).
struct source {
  std::span<const std::uint8_t> in;
  std::size_t pos = 0;
  std::uint32_t next() noexcept {
    std::uint32_t v = 0;
    for (unsigned i = 0; i < 4; ++i)
      v |= std::uint32_t{pos < in.size() ? in[pos++] : std::uint8_t{0}} << (8 * i);
    return v;
  }
};

class i2c_bus {
public:
  explicit i2c_bus(source* s) noexcept : s_(s) {}
  template <vtr::regs::word T>
  T read(std::uint32_t off) noexcept {
    if (off == dw::i2c_regs::comp_type)
      return static_cast<T>(dw::i2c_regs::comp_type_value);
    if (off == dw::i2c_regs::comp_param_1)
      return static_cast<T>(0x001f'1f0au); // 32-entry FIFOs
    return static_cast<T>(s_->next());
  }
  template <vtr::regs::word T>
  void write(std::uint32_t, T) noexcept {}

private:
  source* s_;
};

// The recovery lines, read from the input.
struct hostile_lines {
  source* input;
  void to_gpio() noexcept {}
  void to_i2c() noexcept {}
  void pull_scl(bool) noexcept {}
  void pull_sda(bool) noexcept {}
  [[nodiscard]] bool scl() noexcept { return (input->next() & 1u) != 0; }
  [[nodiscard]] bool sda() noexcept { return (input->next() & 1u) != 0; }
};

// CTRLR0, TXFTLR and RXFTLR keep what was written (below a 32-entry FIFO for the
// thresholds), so the probes find a sound block; the rest comes from the input.
class ssi_bus {
public:
  explicit ssi_bus(source* s) noexcept : s_(s) {}
  template <vtr::regs::word T>
  T read(std::uint32_t off) noexcept {
    switch (off) {
    case dw::ssi_regs::ctrlr0:
      return static_cast<T>(ctrlr0_);
    case dw::ssi_regs::txftlr:
      return static_cast<T>(txftlr_);
    case dw::ssi_regs::rxftlr:
      return static_cast<T>(rxftlr_);
    default:
      return static_cast<T>(s_->next());
    }
  }
  template <vtr::regs::word T>
  void write(std::uint32_t off, T v) noexcept {
    const auto value = static_cast<std::uint32_t>(v);
    if (off == dw::ssi_regs::ctrlr0)
      ctrlr0_ = value;
    else if (off == dw::ssi_regs::txftlr && value < 32)
      txftlr_ = value;
    else if (off == dw::ssi_regs::rxftlr && value < 32)
      rxftlr_ = value;
  }

private:
  source* s_;
  std::uint32_t ctrlr0_ = 0, txftlr_ = 0, rxftlr_ = 0;
};

// COMP_PARAM_1 and COMP_PARAM_2 answer as a 16-entry block with 32-bit words, a master or a
// slave build; the rest comes from the input.
class i2s_bus {
public:
  i2s_bus(source* s, bool master) noexcept : s_(s), master_(master) {}
  template <vtr::regs::word T>
  T read(std::uint32_t off) noexcept {
    if (off == dw::i2s_regs::comp_param_1)
      return static_cast<T>(master_ ? 0x0004'007eu : 0x0004'006eu);
    if (off == dw::i2s_regs::comp_param_2)
      return static_cast<T>(4u);
    return static_cast<T>(s_->next());
  }
  template <vtr::regs::word T>
  void write(std::uint32_t, T) noexcept {}

private:
  source* s_;
  bool master_;
};

template <class D, class M, class C>
vtr::task<void> send(D& d, vtr::lease buf, M msg, C& out, bool& done) {
  out = co_await d.transfer(std::move(buf), msg);
  done = true;
}

// Polls every 50 µs of virtual time for at most one second; aborts if the transfer is not
// done by then.
template <class Ctl>
void run(Ctl& ctl, vclock& clock, vtr::task<void> t, const bool& done) {
  vtr::designware::testing::done_hook hook;
  vtr::start_detached(std::move(t), &hook);
  for (int i = 0; i < 20'000 && !hook.done; ++i) {
    (void)ctl.poll();
    clock.at = clock.at + vtr::time::microseconds(50);
  }
  if (!hook.done || !done)
    std::abort(); // a bound did not hold
}

void fuzz_i2c(source& s, unsigned pick, bool irqs) {
  vclock clock;
  dw::i2c_controller<i2c_bus, vclock, hostile_lines> ctl(
      i2c_bus(&s), clock, {.clock_hz = 200'000'000, .max_hz = 400'000, .interrupts = irqs},
      hostile_lines{&s});
  if (!ctl.start())
    std::abort(); // the identification registers are sound
  auto d = ctl.attach({vtr::i2c::address::seven(0x50), 400'000});
  if (!d)
    std::abort();
  vtr::fixed_buffer_pool<64, 1> pool;
  vtr::lease buf = pool.try_acquire();
  (void)buf.append(40);
  const vtr::i2c::message msgs[] = {vtr::i2c::message::write(40), vtr::i2c::message::read(40),
                                    vtr::i2c::message::write_read(2, 38),
                                    vtr::i2c::message::probe()};
  const vtr::i2c::message msg = msgs[pick];
  if (pick == 3)
    buf = pool.try_acquire(); // a probe moves no bytes
  vtr::i2c::completion c;
  bool done = false;
  run(ctl, clock, send(*d, std::move(buf), msg, c, done), done);
  if (c.transferred > 40 || ctl.in_flight())
    std::abort();
}

void fuzz_ssi(source& s, unsigned pick, bool irqs) {
  vclock clock;
  dw::ssi_controller<ssi_bus, vclock> ctl(
      ssi_bus(&s), clock, {.clock_hz = 200'000'000, .native_selects = 2, .interrupts = irqs});
  if (!ctl.start())
    std::abort();
  auto d = ctl.attach({.chip_select = 0,
                       .word_bits = static_cast<std::uint8_t>(pick == 3 ? 16 : 8),
                       .max_hz = 10'000'000});
  if (!d)
    std::abort();
  vtr::fixed_buffer_pool<64, 1> pool;
  vtr::lease buf = pool.try_acquire();
  (void)buf.append(32);
  const vtr::spi::message msgs[] = {vtr::spi::message::write(32), vtr::spi::message::read(32),
                                    vtr::spi::message::write_read(4, 28),
                                    vtr::spi::message::exchange(32)};
  vtr::spi::completion c;
  bool done = false;
  run(ctl, clock, send(*d, std::move(buf), msgs[pick], c, done), done);
  if (c.transferred > 32)
    std::abort();
}

template <class P>
vtr::task<void> stream(P& port, vtr::lease out, vtr::lease in, unsigned pick,
                       vtr::i2s::completion& wrote, vtr::i2s::completion& read, bool& done) {
  if (pick == 1) {
    read = co_await port.read(std::move(in), 40);
  } else if (pick == 2) {
    wrote = co_await port.write(std::move(out));
    read = co_await port.read(std::move(in), 40);
  } else {
    wrote = co_await port.write(std::move(out));
  }
  done = true;
}

void fuzz_i2s(source& s, unsigned pick, bool irqs) {
  vclock clock;
  const bool master = pick != 3;
  dw::i2s_controller<i2s_bus, vclock> ctl(i2s_bus(&s, master), clock,
                                          {.clock_hz = 1'536'000, .interrupts = irqs});
  if (!ctl.start())
    std::abort();
  vtr::i2s::stream_config cfg;
  cfg.role = master ? vtr::i2s::role::controller : vtr::i2s::role::target;
  auto port = ctl.open(cfg);
  if (!port)
    std::abort();
  vtr::fixed_buffer_pool<256, 2> pool;
  vtr::lease out = pool.try_acquire();
  (void)out.append(160); // 40 frames
  vtr::i2s::completion wrote, read;
  bool done = false;
  run(ctl, clock, stream(*port, std::move(out), pool.try_acquire(), pick, wrote, read, done), done);
  if (wrote.transferred > 160 || read.transferred > 160 || read.buffer.size() > 160)
    std::abort();
  port->stop();
  (void)ctl.poll();
  if (ctl.in_flight() != 0)
    std::abort();
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (size < 1)
    return 0;
  source s{std::span(data + 1, size - 1)};
  const unsigned pick = (data[0] >> 1) & 3u;
  const bool irqs = (data[0] & 8u) != 0;
  if ((data[0] & 16u) != 0)
    fuzz_i2s(s, pick, irqs);
  else if ((data[0] & 1u) != 0)
    fuzz_ssi(s, pick, irqs);
  else
    fuzz_i2c(s, pick, irqs);
  return 0;
}
