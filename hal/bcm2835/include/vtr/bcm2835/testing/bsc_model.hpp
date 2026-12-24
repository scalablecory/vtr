// A register model of the BCM2835 BSC (I²C controller), written from the BCM2835 ARM
// Peripherals manual, chapter 3, and its errata, with the bus in virtual time and
// i2c::sim::target register models on it. What it reads into the manual (each is an
// assumption the silicon checks in phase 15; the README lists them):
// - DLEN as written is a register; ST copies it into the transfer's counter. Read while
//   TA or DONE it is the counter, otherwise the value last written. A write byte is
//   counted when it leaves the FIFO for the wire, a read byte when it arrives.
// - ST while a transfer is on queues a START behind it: when the counter reaches 0 the
//   controller sends a repeated START with A, READ and the DLEN written before that ST,
//   instead of STOP. With no START queued it sends STOP and sets DONE. One queued while
//   the STOP goes out begins a new transfer after it, and DONE stays set.
// - A NACK (of the address or a byte) sets ERR, discards a queued START, sends STOP and
//   sets DONE. A target holding SCL past TOUT clocks sets CLKT the same way.
// - A write byte starts only when the FIFO holds one (SCL is held low meanwhile), a read
//   byte only when the receive FIFO has room.
// - C written with I2CEN clear stops a transfer at once (no STOP: the bus is left as it
//   is); CLEAR empties the FIFOs.
// - TXW needs a write under way, fewer than 4 bytes in the FIFO and bytes of the transfer
//   not written to it yet (the manual: 0 with "sufficient data to send", and cleared by
//   writing enough "to complete the transfer"). The interrupt line (irq()) is the level of
//   DONE, TXW and RXR under INTD, INTT and INTR.
// The model counts what the hardware would not accept (violations): a FIFO written full
// or read empty, ST without I2CEN, an odd or zero CDIV, FEDL or REDL above CDIV / 2.
// Faults for the tests: stall (no progress at all), fail_next (the next transfer
// sets DONE after its address with its bytes unmoved), stretch(at, ns).
// Not for images.
#pragma once

#include <array>
#include <cstdint>
#include <utility>
#include <vtr/bcm2835/bsc.hpp>
#include <vtr/i2c/sim.hpp>
#include <vtr/regs/sim.hpp>
#include <vtr/time/time.hpp>

namespace vtr::bcm2835::testing {

inline constexpr std::uint32_t bsc_cdiv_of_zero = 32768; // the divisor when CDIV is 0

// The models' virtual time.
struct vclock {
  time::instant t{};
  [[nodiscard]] time::instant now() const noexcept { return t; }
};

// A FIFO of `N` bytes: push() when it is not full, pop() when it is not empty.
template <std::size_t N>
struct byte_fifo {
  std::array<std::uint8_t, N> b{};
  std::size_t head = 0, count = 0;
  [[nodiscard]] bool empty() const noexcept { return count == 0; }
  [[nodiscard]] bool full() const noexcept { return count == N; }
  void push(std::uint8_t byte) noexcept {
    b[(head + count) % N] = byte;
    ++count;
  }
  std::uint8_t pop() noexcept {
    const std::uint8_t v = b[head];
    head = (head + 1) % N;
    --count;
    return v;
  }
  void clear() noexcept { head = count = 0; }
};

// One BSC with its bus: `s.bus()` is the driver's bus, and connect() puts a device on the
// wires.
struct bsc_model {
  using space = regs::sim_space<16>;
  using target = i2c::sim::target;
  space s;
  vclock clock;

  // --- the test's side ------------------------------------------------------------------
  explicit bsc_model(std::uint32_t core = 250'000'000) : core_hz(core) {
    namespace r = bsc_regs;
    for (const std::uint32_t off : {r::c, r::s, r::dlen, r::a, r::fifo, r::div, r::del, r::clkt})
      s.add(off, 4, regs::access::rw, 0, &on_read, &on_write, this);
  }
  // `device` answers at address `at` and must outlive the model; false when the bus is full.
  bool connect(std::uint8_t at, target& device) noexcept {
    for (auto& e : targets)
      if (e.t == nullptr) {
        e = {at, &device};
        return true;
      }
    return false;
  }
  // The next bus event, or max when the bus waits on the driver (or is idle).
  [[nodiscard]] time::instant next_due() const noexcept {
    return phase == phase_t::idle || waiting || stall || stalled ? time::instant::max() : due;
  }
  void advance_to(time::instant until) noexcept {
    while (phase != phase_t::idle && !waiting && !stall && !stalled && due <= until) {
      clock.t = due;
      step();
    }
    if (until > clock.t)
      clock.t = until;
  }
  [[nodiscard]] std::uint32_t hz() const noexcept {
    return core_hz / (div == 0 ? bsc_cdiv_of_zero : div);
  }

  std::uint32_t core_hz;
  bool stall = false;      // nothing moves until cleared
  bool stall_next = false; // the next transfer does not move (until it is stopped)
  bool fail_next = false;
  bool stretch_armed = false;
  std::uint32_t stretch_at = 0;
  time::duration stretch_ns{};
  unsigned violations = 0;
  std::uint64_t transfers = 0, restarts = 0, stops = 0, aborts = 0;
  std::uint32_t last_div = 0, last_clkt = 0, last_del = 0;

  // Registers.
  std::uint32_t c = 0, st = bsc_regs::s_txd | bsc_regs::s_txe, dlen = 0, counter = 0, a = 0,
                div = 0x5dc, del = 0x00300030, clkt = 0x40;
  byte_fifo<bsc_fifo_depth> tx, rx;

private:
  enum class phase_t : std::uint8_t { idle, start, address, byte, stop };
  struct entry {
    std::uint8_t a = 0;
    target* t = nullptr;
  };
  struct pending_t {
    bool queued = false, read = false;
    std::uint32_t len = 0;
    std::uint8_t a = 0;
  };

  static bsc_model& self(void* p) { return *static_cast<bsc_model*>(p); }
  std::int64_t period() const noexcept { return (1'000'000'000ll + hz() - 1) / hz(); }
  target* find(std::uint8_t at) noexcept {
    for (auto& e : targets)
      if (e.t != nullptr && e.a == at)
        return e.t;
    return nullptr;
  }
  std::uint32_t status() const noexcept {
    namespace r = bsc_regs;
    std::uint32_t v = st & (r::s_clkt | r::s_err | r::s_done | r::s_ta);
    v |= tx.empty() ? r::s_txe : 0u;
    v |= !tx.full() ? r::s_txd : 0u;
    v |= !rx.empty() ? r::s_rxd : 0u;
    v |= rx.full() ? r::s_rxf : 0u;
    v |= rx.count >= 12 ? r::s_rxr : 0u;
    v |= (st & r::s_ta) != 0 && !read && tx.count < 4 && counter > tx.count ? r::s_txw : 0u;
    return v;
  }

public:
  [[nodiscard]] bool irq() const noexcept {
    namespace r = bsc_regs;
    const std::uint32_t v = status();
    return ((c & r::c_intd) != 0 && (v & r::s_done) != 0) ||
           ((c & r::c_intt) != 0 && (v & r::s_txw) != 0) ||
           ((c & r::c_intr) != 0 && (v & r::s_rxr) != 0);
  }

private:
  static std::uint64_t on_read(void* p, space::slot& sl) noexcept {
    auto& m = self(p);
    namespace r = bsc_regs;
    switch (sl.offset) {
    case r::c:
      return m.c;
    case r::s:
      return m.status();
    case r::dlen:
      return (m.st & (r::s_ta | r::s_done)) != 0 ? m.counter : m.dlen;
    case r::a:
      return m.a;
    case r::fifo:
      if (m.rx.empty()) {
        ++m.violations;
        return 0;
      }
      {
        const std::uint8_t v = m.rx.pop();
        m.wake();
        return v;
      }
    case r::div:
      return m.div;
    case r::del:
      return m.del;
    default:
      return m.clkt;
    }
  }
  static void on_write(void* p, space::slot& sl, std::uint64_t v64) noexcept {
    auto& m = self(p);
    namespace r = bsc_regs;
    const auto v = static_cast<std::uint32_t>(v64);
    switch (sl.offset) {
    case r::c:
      m.write_c(v);
      break;
    case r::s:
      m.st &= ~(v & (r::s_clkt | r::s_err | r::s_done));
      break;
    case r::dlen:
      m.dlen = v & 0xffffu;
      break;
    case r::a:
      m.a = v & 0x7fu;
      break;
    case r::fifo:
      if (m.tx.full())
        ++m.violations;
      else
        m.tx.push(static_cast<std::uint8_t>(v));
      m.wake();
      break;
    case r::div:
      m.div = v & 0xffffu;
      m.last_div = m.div;
      if (m.div == 1 || (m.div & 1u) != 0)
        ++m.violations;
      break;
    case r::del:
      m.del = v;
      m.last_del = v;
      {
        const std::uint32_t cdiv = m.div == 0 ? bsc_cdiv_of_zero : m.div;
        if ((v >> 16) > cdiv / 2 || (v & 0xffffu) > cdiv / 2)
          ++m.violations;
      }
      break;
    default:
      m.clkt = v & 0xffffu;
      m.last_clkt = m.clkt;
      break;
    }
  }

  void write_c(std::uint32_t v) noexcept {
    namespace r = bsc_regs;
    c = v & ~r::c_st & ~r::c_clear;
    if ((v & (1u << 4)) != 0)
      tx.clear();
    if ((v & (1u << 5)) != 0)
      rx.clear();
    if ((v & r::c_i2cen) == 0) {
      if ((v & r::c_st) != 0)
        ++violations;
      if (phase != phase_t::idle) { // disabled mid-transfer: stopped where it was
        ++aborts;
        if (cur != nullptr)
          cur->stop();
        cur = nullptr;
        phase = phase_t::idle;
        pending = {};
        stalled = false;
        st &= ~r::s_ta;
      }
      return;
    }
    if ((v & r::c_st) == 0)
      return;
    const bool rd = (v & r::c_read) != 0;
    pending = {true, rd, dlen, static_cast<std::uint8_t>(a)};
    if (phase == phase_t::idle)
      new_transfer();
  }

  void new_transfer() noexcept {
    ++transfers;
    st |= bsc_regs::s_ta; // DONE stays until written 1 (the manual: "cleared by writing 1")
    read = pending.read;
    counter = pending.len;
    addr = pending.a;
    pending = {};
    moved = 0;
    failing = std::exchange(fail_next, false);
    stalled = std::exchange(stall_next, false);
    stretching = std::exchange(stretch_armed, false);
    phase = phase_t::start;
    waiting = false;
    due = clock.t + time::nanoseconds(period());
  }

  // A FIFO changed: a byte waiting for one starts now.
  void wake() noexcept {
    if (phase == phase_t::byte && waiting && can_start_byte())
      begin_byte();
  }
  bool can_start_byte() const noexcept { return read ? !rx.full() : !tx.empty(); }

  void begin_byte() noexcept {
    std::int64_t hold = cur != nullptr ? cur->stretch_ns() : 0;
    if (stretching && stretch_at == moved)
      hold += stretch_ns.ns;
    const std::int64_t tout = clkt == 0 ? 0 : static_cast<std::int64_t>(clkt) * period();
    if (tout != 0 && hold > tout) {
      waiting = false;
      byte_clkt = true;
      due = clock.t + time::nanoseconds(tout);
      return;
    }
    byte_clkt = false;
    waiting = false;
    if (!read) {
      byte = tx.pop();
      --counter;
    }
    due = clock.t + time::nanoseconds(hold + 9 * period());
  }

  void end_with(std::uint32_t flag) noexcept {
    st |= flag;
    pending = {};
    phase = phase_t::stop;
    waiting = false;
    due = clock.t + time::nanoseconds(period());
  }

  void step() noexcept {
    namespace r = bsc_regs;
    switch (phase) {
    case phase_t::idle:
      return;
    case phase_t::start:
      phase = phase_t::address;
      due = clock.t + time::nanoseconds(9 * period());
      return;
    case phase_t::address: {
      cur = find(addr);
      if (cur == nullptr || !cur->start(read)) {
        end_with(r::s_err);
        return;
      }
      if (failing) { // the injected fault: DONE with the bytes unmoved
        failing = false;
        phase = phase_t::stop;
        due = clock.t + time::nanoseconds(period());
        return;
      }
      segment_end_or_byte();
      return;
    }
    case phase_t::byte: {
      if (byte_clkt) {
        end_with(r::s_clkt);
        return;
      }
      if (read) {
        rx.push(cur->read(counter == 1));
        --counter;
      } else if (!cur->write(byte)) {
        end_with(r::s_err);
        return;
      }
      ++moved;
      segment_end_or_byte();
      return;
    }
    case phase_t::stop:
      if (cur != nullptr)
        cur->stop();
      cur = nullptr;
      ++stops;
      st |= r::s_done;
      st &= ~r::s_ta;
      phase = phase_t::idle;
      if (pending.queued)
        new_transfer();
      return;
    }
  }

  void segment_end_or_byte() noexcept {
    if (counter != 0) {
      phase = phase_t::byte;
      waiting = true;
      if (can_start_byte())
        begin_byte();
      return;
    }
    if (pending.queued) { // a repeated START
      ++restarts;
      read = pending.read;
      counter = pending.len;
      addr = pending.a;
      pending = {};
      phase = phase_t::start;
      waiting = false;
      due = clock.t + time::nanoseconds(period());
      return;
    }
    phase = phase_t::stop;
    waiting = false;
    due = clock.t + time::nanoseconds(period());
  }

  std::array<entry, 4> targets{};
  phase_t phase = phase_t::idle;
  bool waiting = false, read = false, failing = false, stretching = false, byte_clkt = false,
       stalled = false;
  time::instant due{};
  std::uint8_t addr = 0, byte = 0;
  std::uint32_t moved = 0;
  target* cur = nullptr;
  pending_t pending{};
};

} // namespace vtr::bcm2835::testing
