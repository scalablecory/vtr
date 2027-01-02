// The designware controllers over hostile status registers: every read of IC_RAW_INTR_STAT,
// IC_TX_ABRT_SOURCE, IC_ENABLE_STATUS, the FIFO levels and IC_DATA_CMD (I²C), of RISR,
// RXFLR, TXFLR, SR and DR (SPI), or of ISR, ROR, TOR, LRBR and RRBR (I²S), and every read of
// the I²C recovery lines, comes from the input, all ones included. The identification
// registers answer as a sound block, so start succeeds. DW_axi_dmac (bit 5): every read of
// its registers but COMPVER and RESET comes from the input (INTSTATUS, CHEN, STATUS, all
// ones included), and each enable is followed by the input overwriting the channel's items
// as a hostile write-back; then decode_intstatus and chain_progress on input directly.
// Input: byte 0 picks the controller (bit 5: DMA, else bit 4: I²S, else bit 0: SPI), the
// message (bits 1 to 2: for I²S a write, a read, both at once, or a write in the target
// role; for DMA a copy, to a peripheral, from one, or the decoders alone) and whether it
// runs by interrupt (bit 3); then one little-endian dword per hostile read
// (designware_seeds.py writes seeds). Checked: the operations complete within one second of
// virtual time (their bounds hold whatever the registers say), with no more bytes moved
// than they have, and the controller is idle after.
#include <array>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <span>
#include <utility>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/designware/axi_dma_queue.hpp>
#include <vtr/designware/axi_dmac.hpp>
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
  vtr::fixed_buffer_pool<64, 2> pool; // the probe's is taken while the first is held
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

// --- DW_axi_dmac -------------------------------------------------------------------------

// The engine's memory: the items of channel 0, then two 64-byte buffers.
struct dma_memory {
  alignas(64) std::array<dw::axi_lli, 8> items{};
  alignas(64) std::array<std::byte, 128> data{};
};

// Identity addresses inside the memory.
struct dma_domain {
  static constexpr bool coherent = true;
  dma_memory* mem = nullptr;
  std::expected<vtr::dma_addr, vtr::machine::dma_error>
  translate(std::span<const std::byte> region) const noexcept {
    const auto* lo = reinterpret_cast<const std::byte*>(mem);
    if (region.data() < lo || region.data() + region.size() > lo + sizeof(dma_memory))
      return std::unexpected(vtr::machine::dma_error::unaddressable);
    return vtr::dma_addr{reinterpret_cast<std::uintptr_t>(region.data())};
  }
  std::expected<vtr::dma_addr, vtr::machine::dma_error> map(const vtr::lease& buffer,
                                                            vtr::machine::dma_direction) noexcept {
    return translate(vtr::machine::dma_range(buffer));
  }
  void unmap(const vtr::lease&, vtr::machine::dma_direction) noexcept {}
  std::expected<vtr::dma_addr, vtr::machine::dma_error>
  map_static(std::span<const std::byte> region) noexcept {
    return translate(region);
  }
  void unmap_static(std::span<const std::byte>) noexcept {}
};

// COMPVER sound and RESET done; every other read from the input. A CHEN write that enables
// channel 0 is followed by the input written over its items.
class dmac_bus {
public:
  dmac_bus(source* s, dma_memory* mem) noexcept : s_(s), mem_(mem) {}
  template <vtr::regs::word T>
  T read(std::uint32_t off) noexcept {
    if (off == dw::axi_regs::compver)
      return static_cast<T>(0x3130'322au);
    if (off == dw::axi_regs::reset)
      return 0;
    return static_cast<T>(s_->next());
  }
  template <vtr::regs::word T>
  void write(std::uint32_t off, T value) noexcept {
    if (off != dw::axi_regs::chen_l || (value & 1u) == 0)
      return;
    auto* words = reinterpret_cast<std::uint32_t*>(mem_->items.data());
    for (std::size_t i = 0; i < sizeof(mem_->items) / 4; ++i)
      words[i] = s_->next();
  }

private:
  source* s_;
  dma_memory* mem_;
};

using dmac_t = dw::axi_dmac<dmac_bus, dma_domain>;
using dma_queue_t = dw::axi_dma_queue<dmac_t, vclock>;

vtr::task<void> dma_op(dma_queue_t& q, vtr::lease a, vtr::lease b, unsigned pick,
                       dw::dma_completion& out, bool& done) {
  const dw::dma_peripheral end{vtr::dma_addr{0x4000'0000}, 3, 4, 4};
  if (pick == 0)
    out = co_await q.copy(std::move(a), std::move(b));
  else if (pick == 1)
    out = co_await q.to_peripheral(std::move(a), end);
  else
    out = co_await q.from_peripheral(std::move(b), end);
  done = true;
}

void fuzz_dma(source& s, unsigned pick, bool irqs) {
  // The decoders on input: an end never past the total, an event never both gone and other.
  const dw::channel_event ev = dw::decode_intstatus(s.next());
  if (ev.gone && (ev.done || ev.error))
    std::abort();
  dma_memory mem;
  auto* words = reinterpret_cast<std::uint32_t*>(mem.items.data());
  for (std::size_t i = 0; i < sizeof(mem.items) / 4; ++i)
    words[i] = s.next();
  const std::uint32_t width = 1u << (s.next() % 3), status = s.next(), total = s.next() % 4096;
  if (dw::chain_progress(mem.items, width, status, total) > total)
    std::abort();
  if (pick == 3)
    return;
  vclock clock;
  dma_domain domain{&mem};
  dmac_t dmac(dmac_bus(&s, &mem), domain, {.max_block_items = 4, .interrupts = irqs});
  if (!dmac.start())
    return; // a channel that reads as still enabled after the reset: refused, fine
  auto ch = dmac.claim(0, mem.items);
  if (!ch)
    std::abort();
  dma_queue_t q(std::move(*ch), clock, {.slack = vtr::time::milliseconds(1)});
  const auto lease_at = [&](std::size_t off) {
    vtr::lease held = vtr::lease::borrow(std::span<std::byte>(mem.data.data() + off, 64));
    (void)held.append(64);
    return held;
  };
  dw::dma_completion c;
  bool done = false;
  run(q, clock, dma_op(q, lease_at(0), lease_at(64), pick, c, done), done);
  if (c.transferred > 64 || q.in_flight() != 0)
    std::abort();
}

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (size < 1)
    return 0;
  source s{std::span(data + 1, size - 1)};
  const unsigned pick = (data[0] >> 1) & 3u;
  const bool irqs = (data[0] & 8u) != 0;
  if ((data[0] & 32u) != 0)
    fuzz_dma(s, pick, irqs);
  else if ((data[0] & 16u) != 0)
    fuzz_i2s(s, pick, irqs);
  else if ((data[0] & 1u) != 0)
    fuzz_ssi(s, pick, irqs);
  else
    fuzz_i2c(s, pick, irqs);
  return 0;
}
