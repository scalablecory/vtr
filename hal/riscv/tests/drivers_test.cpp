// hal/riscv on the host: the NS16550 and machine timer drivers over simulated registers,
// and the bound on the PLIC handler's claims.
#include <string>
#include <vector>
#include <vtr/regs/sim.hpp>
#include <vtr/riscv/interrupt_hook.hpp>
#include <vtr/riscv/mtimer.hpp>
#include <vtr/riscv/ns16550.hpp>
#include <vtr/riscv/plic.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;

namespace {
using sim = regs::sim_space<16>;
using u64 = std::uint64_t;
} // namespace

TEST_CASE("riscv ns16550: init programs the divisor, 8N1, FIFOs, no interrupts; a stuck "
          "transmitter drops") {
  namespace n = riscv::ns16550;
  struct model {
    sim s;
    std::string out;
    std::vector<std::pair<unsigned, unsigned>> writes; // (offset, value) in order
    bool dlab = false;
    unsigned busy_reads = 0; // LSR reads that report the transmitter busy
  } u;
  u.s.add<n::thr_dll>(
      0, nullptr,
      [](void* ctx, sim::slot& sl, std::uint64_t v) noexcept {
        auto& m = *static_cast<model*>(ctx);
        m.writes.emplace_back(0, static_cast<unsigned>(v));
        if (!m.dlab)
          m.out.push_back(static_cast<char>(v));
        sl.value = v;
      },
      &u);
  u.s.add<n::ier_dlm>(
      0x0f, nullptr,
      [](void* ctx, sim::slot& sl, std::uint64_t v) noexcept {
        static_cast<model*>(ctx)->writes.emplace_back(1, static_cast<unsigned>(v));
        sl.value = v;
      },
      &u);
  u.s.add<n::fcr>(
      0, nullptr,
      [](void* ctx, sim::slot& sl, std::uint64_t v) noexcept {
        static_cast<model*>(ctx)->writes.emplace_back(2, static_cast<unsigned>(v));
        sl.value = v;
      },
      &u);
  u.s.add<n::lcr>(
      0, nullptr,
      [](void* ctx, sim::slot& sl, std::uint64_t v) noexcept {
        auto& m = *static_cast<model*>(ctx);
        m.writes.emplace_back(3, static_cast<unsigned>(v));
        m.dlab = (v & 0x80) != 0;
        sl.value = v;
      },
      &u);
  u.s.add<n::lsr>(
      0x60,
      [](void* ctx, sim::slot&) noexcept -> std::uint64_t {
        auto& m = *static_cast<model*>(ctx);
        if (m.busy_reads == 0)
          return 0x60;
        --m.busy_reads;
        return 0x00;
      },
      nullptr, &u);
  n::uart uart(u.s.bus());
  uart.init(2); // 3.6864 MHz / (16 * 115200)
  const std::vector<std::pair<unsigned, unsigned>> expected{{1, 0},    {3, 0x80}, {0, 2},   {1, 0},
                                                            {3, 0x03}, {1, 0},    {2, 0x07}};
  CHECK(u.writes == expected);
  CHECK(u.out.empty()); // the divisor went to the latch, not the transmitter
  u.writes.clear();
  uart.init(0); // clamped to 1
  CHECK_EQ(u.writes[2].second, 1u);
  u.busy_reads = 3;
  CHECK(uart.put('h'));
  CHECK(uart.put('i'));
  CHECK(u.out == "hi");
  u.busy_reads = 1'000'000; // never drains
  CHECK(!uart.put('!'));
  CHECK_EQ(uart.dropped(), 1u);
  CHECK(u.out == "hi");
  CHECK_EQ(u.s.faults(), 0u);
}

TEST_CASE("riscv mtimer: read_time is consistent across a carry into the high word") {
  namespace t = riscv::mtimer;
  struct model {
    sim s;
    u64 time = 0;
    unsigned reads = 0; // the counter advances by `step` before every read
    u64 step = 0;
    bool frozen_high = true;
  } m;
  auto rd_lo = [](void* ctx, sim::slot&) noexcept -> std::uint64_t {
    auto& x = *static_cast<model*>(ctx);
    x.time += x.step;
    ++x.reads;
    return static_cast<std::uint32_t>(x.time);
  };
  auto rd_hi = [](void* ctx, sim::slot&) noexcept -> std::uint64_t {
    auto& x = *static_cast<model*>(ctx);
    x.time += x.step;
    ++x.reads;
    return static_cast<std::uint32_t>(x.time >> 32);
  };
  m.s.add<t::lo>(0, rd_lo, nullptr, &m);
  m.s.add<t::hi>(0, rd_hi, nullptr, &m);
  regs::block b(m.s.bus());
  m.time = (u64{7} << 32) | 0x1234;
  CHECK_EQ(t::read_time(b), (u64{7} << 32) | 0x1234);
  // Just below a carry, advancing on every read: the first high word goes stale, the
  // retry reads a consistent pair, never 7:00000001 nor 8:ffffffff.
  m.time = (u64{7} << 32) | 0xfffffffeu;
  m.step = 1;
  const u64 r = t::read_time(b);
  CHECK(r >= (u64{8} << 32) && r <= m.time);
  // A high word that changes on every read: bounded, and never later than the counter.
  m.step = u64{1} << 32;
  m.reads = 0;
  const u64 g = t::read_time(b);
  CHECK(m.reads <= 1 + 2 * t::max_tries);
  CHECK_EQ(static_cast<std::uint32_t>(g), 0u);
  CHECK(g <= m.time);
  CHECK_EQ(m.s.faults(), 0u);
}

TEST_CASE("riscv mtimer: set_compare writes low to max, then high, then low; disarm") {
  namespace t = riscv::mtimer;
  struct model {
    sim s;
    std::vector<std::pair<unsigned, std::uint32_t>> writes;
  } m;
  m.s.add<t::lo>(
      0, nullptr,
      [](void* ctx, sim::slot& sl, std::uint64_t v) noexcept {
        static_cast<model*>(ctx)->writes.emplace_back(0, static_cast<std::uint32_t>(v));
        sl.value = v;
      },
      &m);
  m.s.add<t::hi>(
      0, nullptr,
      [](void* ctx, sim::slot& sl, std::uint64_t v) noexcept {
        static_cast<model*>(ctx)->writes.emplace_back(4, static_cast<std::uint32_t>(v));
        sl.value = v;
      },
      &m);
  regs::block b(m.s.bus());
  t::set_compare(b, (u64{3} << 32) | 0x10);
  const std::vector<std::pair<unsigned, std::uint32_t>> order{
      {0, 0xffffffffu}, {4, 3u}, {0, 0x10u}};
  CHECK(m.writes == order);
  CHECK_EQ(m.s.peek(0) | (m.s.peek(4) << 32), (u64{3} << 32) | 0x10);
  t::disarm(b);
  CHECK_EQ(m.s.peek(0) | (m.s.peek(4) << 32), ~u64{0});
  CHECK_EQ(m.s.faults(), 0u);
}

// Review P9R-15: the PLIC handler's claims are bounded. A conforming PLIC empties after
// at most one claim per source; one whose claim register keeps a source id is refused
// after that many, not followed for good.
TEST_CASE("riscv plic: claims are taken until 0, at most one per source; a stuck register "
          "is refused") {
  namespace p = riscv::plic::detail;
  std::vector<std::uint32_t> taken;
  const auto take = [&](std::uint32_t id) { taken.push_back(id); };
  // Two pending, then none.
  std::vector<std::uint32_t> pending{3, 7};
  std::size_t next = 0;
  const auto from_list = [&]() -> std::uint32_t {
    return next < pending.size() ? pending[next++] : 0;
  };
  CHECK(p::claim_all(from_list, take));
  CHECK(taken == pending);
  // Every source pending at once: still drained.
  pending.clear();
  for (std::uint32_t s = 1; s <= 1023; ++s)
    pending.push_back(s);
  taken.clear();
  next = 0;
  CHECK(p::claim_all(from_list, take));
  CHECK_EQ(taken.size(), 1023u);
  // A register that keeps reading source 5 (until a read far past the bound, so an
  // unbounded loop ends and is seen): refused after 1023 claims.
  unsigned reads = 0;
  const auto stuck = [&]() -> std::uint32_t { return ++reads < 100'000 ? 5 : 0; };
  taken.clear();
  CHECK(!p::claim_all(stuck, take));
  CHECK_EQ(taken.size(), std::size_t{p::max_claims});
  CHECK(reads <= p::max_claims + 1);
}

TEST_CASE("riscv interrupt hook: the HAL goes on to handle software, timer and external "
          "interrupts only") {
  using vtr::riscv::handled_by_machine;
  CHECK(handled_by_machine(0x80000003u));
  CHECK(handled_by_machine(vtr::riscv::machine_timer_cause));
  CHECK(handled_by_machine(0x8000000bu));
  CHECK(!handled_by_machine(0x80000001u)); // supervisor software: the image's alone
  CHECK(!handled_by_machine(0x80000009u));
  CHECK(!handled_by_machine(0x80000013u)); // a platform's local interrupt (code 19)
}
