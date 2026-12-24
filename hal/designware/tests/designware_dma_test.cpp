// designware DMA: the DW_axi_dmac controller and its lease queue over the register model
// (vtr/designware/testing/axi_dmac_model.hpp), with memory and a FIFO peripheral behind the
// model's port: start and its refusals; claims; copies chained across items, polled and by
// interrupt; peripheral transfers paced by the handshake, bursts and singles, never
// overflowing the FIFO; engine errors and decode errors as fault; the bound; cancels; a
// wedged channel keeping its leases; stale tickets; a dropped link; the barrier before the
// enable; the domain's maps balanced.
#include <array>
#include <cstring>
#include <vtr/designware/axi_dma_queue.hpp>
#include <vtr/designware/axi_dmac.hpp>
#include <vtr/designware/testing/axi_dmac_model.hpp>
#include <vtr/designware/testing/drive.hpp>
#include <vtr/designware/testing/lockstep.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using designware::dma_error;
using designware::dma_state;
using designware::testing::axi_dmac_model;
using designware::testing::dma_request;
using designware::testing::drive;
using designware::testing::vclock;

namespace {

constexpr std::uint64_t mem_bus = 0x2000'0000, fifo_bus = 0x4000'0000;
constexpr std::size_t mem_bytes = 64 * 1024;
constexpr unsigned tx_hs = 13, rx_hs = 12;

// The test memory as the engine sees it from mem_bus; counts maps by direction.
struct mem_domain {
  static constexpr bool coherent = true;
  std::byte* base = nullptr;
  unsigned maps = 0, unmaps = 0, statics = 0;
  bool refuse = false;
  std::expected<dma_addr, machine::dma_error> translate(std::span<const std::byte> s) const {
    if (refuse || s.data() < base || s.data() + s.size() > base + mem_bytes)
      return std::unexpected(machine::dma_error::unaddressable);
    return dma_addr{mem_bus + static_cast<std::uint64_t>(s.data() - base)};
  }
  std::expected<dma_addr, machine::dma_error> map(const lease& buffer, machine::dma_direction) {
    const auto a = translate(machine::dma_range(buffer));
    maps += a ? 1u : 0u;
    return a;
  }
  void unmap(const lease&, machine::dma_direction) { ++unmaps; }
  std::expected<dma_addr, machine::dma_error> map_static(std::span<const std::byte> s) {
    const auto a = translate(s);
    statics += a ? 1u : 0u;
    return a;
  }
  void unmap_static(std::span<const std::byte>) {}
};
static_assert(machine::dma_domain<mem_domain>);
// The same as a domain that is not coherent.
struct line_domain : mem_domain {
  static constexpr bool coherent = false;
};

// A peripheral with a TX FIFO the engine fills (an item leaves every `period`) and an RX
// FIFO an item arrives in every `period` while `to_send` lasts. A request is a burst while
// `burst` items fit (or wait), a single one while one does.
struct fifo_peripheral {
  vclock clock;
  time::duration period = time::microseconds(1);
  std::uint32_t depth = 8, burst = 4;
  std::uint32_t tx = 0, rx = 0, to_send = 0, next_word = 0x100;
  std::array<std::uint32_t, 4096> sunk{};
  std::size_t sunk_n = 0;
  unsigned overflows = 0, underflows = 0;
  time::instant tx_at{}, rx_at{};
  bool asserts = true; // false: never requests (a peripheral that stalls)

  dma_request request(unsigned hs) const {
    if (!asserts)
      return dma_request::none;
    if (hs == tx_hs)
      return depth - tx >= burst ? dma_request::burst
             : depth - tx >= 1   ? dma_request::single
                                 : dma_request::none;
    if (hs == rx_hs)
      return rx >= burst ? dma_request::burst : rx >= 1 ? dma_request::single : dma_request::none;
    return dma_request::none;
  }
  void push(std::uint32_t v) {
    if (tx >= depth) {
      ++overflows;
      return;
    }
    if (tx == 0)
      tx_at = clock.at + period;
    ++tx;
    if (sunk_n < sunk.size())
      sunk[sunk_n++] = v;
  }
  std::uint32_t pop() {
    if (rx == 0) {
      ++underflows;
      return 0;
    }
    --rx;
    return next_word - rx - 1;
  }
  void start_rx(std::uint32_t n) {
    to_send = n;
    rx_at = clock.at + period;
  }
  time::instant next_due() const {
    time::instant t = time::instant::max();
    if (tx > 0)
      t = tx_at;
    if (to_send > 0 && rx < depth && rx_at < t)
      t = rx_at;
    return t;
  }
  void advance_to(time::instant until) {
    for (;;) {
      const time::instant t = next_due();
      if (t > until)
        break;
      clock.at = t;
      if (tx > 0 && tx_at == t) {
        --tx;
        tx_at = t + period;
      }
      if (to_send > 0 && rx < depth && rx_at == t) {
        ++rx;
        ++next_word;
        --to_send;
        rx_at = t + period;
      }
    }
    if (until > clock.at)
      clock.at = until;
  }
  bool irq() const { return false; }
};

struct port final : designware::testing::axi_port {
  std::byte* mem = nullptr;
  fifo_peripheral* per = nullptr;
  unsigned bad_widths = 0;
  bool read(std::uint64_t a, unsigned n, std::uint32_t& out) override {
    out = 0;
    if (a >= mem_bus && a + n <= mem_bus + mem_bytes) {
      std::memcpy(&out, mem + (a - mem_bus), n);
      return true;
    }
    if (a == fifo_bus + 4) {
      out = per->pop();
      return true;
    }
    return false;
  }
  bool write(std::uint64_t a, unsigned n, std::uint32_t v) override {
    if (a >= mem_bus && a + n <= mem_bus + mem_bytes) {
      std::memcpy(mem + (a - mem_bus), &v, n);
      return true;
    }
    if (a == fifo_bus) {
      per->push(v);
      return true;
    }
    return false;
  }
  dma_request request(unsigned hs) override { return per->request(hs); }
};
port make_port(std::byte* mem, fifo_peripheral* per) {
  port p;
  p.mem = mem;
  p.per = per;
  return p;
}

using dmac_t = designware::axi_dmac<axi_dmac_model::bus, mem_domain>;
using queue_t = designware::axi_dma_queue<dmac_t, vclock>;
using sim_t = designware::testing::lockstep<axi_dmac_model, fifo_peripheral>;

// The items live at the start of the memory: 16 a channel.
constexpr std::size_t items_per_channel = 16;
constexpr std::size_t data_at = 8 * items_per_channel * sizeof(designware::axi_lli);

struct rig {
  explicit rig(designware::axi_dmac_config c = {}) : dmac(axi_dmac_model::bus(model), domain, c) {
    std::memset(mem.data(), 0, mem.size());
    started = dmac.start().has_value();
  }
  alignas(64) std::array<std::byte, mem_bytes> mem{};
  mem_domain domain{mem.data()};
  fifo_peripheral per;
  port engine_port = make_port(mem.data(), &per);
  axi_dmac_model model{engine_port};
  sim_t sim{model, per};
  dmac_t dmac;
  bool started = false;
  designware::testing::run_stats last{};

  std::span<designware::axi_lli> items(unsigned ch, std::size_t n = items_per_channel) {
    auto* first = reinterpret_cast<designware::axi_lli*>(mem.data()) + ch * items_per_channel;
    return {first, n};
  }
  // `n` bytes at `off` past the items, as a lease holding them.
  lease buf(std::size_t off, std::uint32_t n) {
    lease held = lease::borrow(std::span<std::byte>(mem.data() + data_at + off, n));
    held.append(n);
    return held;
  }
  std::byte* at(std::size_t off) { return mem.data() + data_at + off; }
  void fill(std::size_t off, std::uint32_t n, std::uint8_t seed) {
    for (std::uint32_t i = 0; i < n; ++i)
      at(off)[i] = static_cast<std::byte>(seed + i * 7);
  }
  queue_t queue(unsigned ch, designware::dma_queue_config c = {}) {
    auto claimed = dmac.claim(ch, items(ch));
    REQUIRE(claimed.has_value());
    return queue_t(std::move(*claimed), model.clock, c);
  }
  bool run(queue_t& q, task<void> t, bool interrupts = false) {
    return drive(q, sim, std::move(t), interrupts, &last);
  }
};

template <class Queue>
task<void> copy_into(Queue& q, lease src, lease dst, designware::dma_completion& out,
                     io::cancel_token t = {}) {
  out = co_await q.copy(std::move(src), std::move(dst), t);
}
task<void> send_to(queue_t& q, lease src, designware::dma_peripheral p,
                   designware::dma_completion& out, io::cancel_token t = {}) {
  out = co_await q.to_peripheral(std::move(src), p, t);
}
template <class Queue>
task<void> take_from(Queue& q, lease dst, designware::dma_peripheral p,
                     designware::dma_completion& out) {
  out = co_await q.from_peripheral(std::move(dst), p);
}

const designware::dma_peripheral tx_end{dma_addr{fifo_bus}, tx_hs, 4, 4};
const designware::dma_peripheral rx_end{dma_addr{fifo_bus + 4}, rx_hs, 4, 4};

// The error of a result, or no error.
template <class R>
dma_error err(const R& r) {
  return r.has_value() ? dma_error{} : r.error();
}

bool same(rig& r, std::size_t a, std::size_t b, std::uint32_t n) {
  return std::memcmp(r.at(a), r.at(b), n) == 0;
}

} // namespace

TEST_CASE("dma: start resets the engine and enables it, with INT_EN only for interrupts") {
  rig r;
  REQUIRE(r.started);
  CHECK_EQ(r.dmac.version(), axi_dmac_model::compver_value);
  CHECK_EQ(r.model.read(designware::axi_regs::cfg), designware::axi_regs::cfg_dmac_en);
  rig irq({.interrupts = true});
  CHECK_EQ(irq.model.read(designware::axi_regs::cfg),
           designware::axi_regs::cfg_dmac_en | designware::axi_regs::cfg_int_en);
  CHECK_EQ(r.model.violations(), 0u);
}

TEST_CASE("dma: start refuses a bad config, a dropped link and a reset that never ends") {
  rig bad({.channels = 0});
  CHECK(!bad.started);
  rig gone;
  gone.model.gone = true;
  CHECK_EQ(err(gone.dmac.start()), dma_error::fault);
  CHECK_EQ(gone.dmac.stats().gone, 1u);
  rig stuck;
  stuck.model.reset_stuck = true;
  CHECK_EQ(err(stuck.dmac.start()), dma_error::fault);
  CHECK(!stuck.dmac.started());
  CHECK_EQ(err(stuck.dmac.claim(0, stuck.items(0))), dma_error::not_started);
}

TEST_CASE("dma: a channel is claimed once; past the channels, misaligned or unreachable refused") {
  rig r({.channels = 4});
  auto a = r.dmac.claim(0, r.items(0));
  REQUIRE(a.has_value());
  CHECK_EQ(err(r.dmac.claim(0, r.items(1))), dma_error::in_use);
  CHECK_EQ(err(r.dmac.claim(4, r.items(4))), dma_error::not_started);
  const std::span<designware::axi_lli> skew(
      reinterpret_cast<designware::axi_lli*>(r.mem.data() + 32), 1);
  CHECK_EQ(err(r.dmac.claim(1, skew)), dma_error::invalid_argument);
  r.domain.refuse = true;
  CHECK_EQ(err(r.dmac.claim(1, r.items(1))), dma_error::unaddressable);
  r.domain.refuse = false;
  CHECK_EQ(err(r.dmac.start()), dma_error::busy); // a channel is claimed
  *a = {};                                        // released: claimable again
  CHECK(r.dmac.claim(0, r.items(0)).has_value());
}

TEST_CASE("dma: a copy arrives whole and completes once, polled") {
  rig r;
  auto q = r.queue(0);
  r.fill(0, 1000, 3);
  designware::dma_completion c;
  CHECK(r.run(q, copy_into(q, r.buf(0, 1000), r.buf(4096, 1000), c)));
  CHECK(c.status.has_value());
  CHECK_EQ(c.transferred, 1000u);
  CHECK(same(r, 0, 4096, 1000));
  CHECK(c.buffer && c.destination);
  CHECK_EQ(r.domain.maps, r.domain.unmaps);
  CHECK_EQ(q.in_flight(), 0u);
  CHECK(!r.model.running(0));
  CHECK_EQ(r.model.violations(), 0u);
}

TEST_CASE("dma: a copy by interrupt polls only on the line, which is low after") {
  rig r({.interrupts = true});
  auto q = r.queue(2);
  r.fill(0, 512, 9);
  designware::dma_completion c;
  CHECK(r.run(q, copy_into(q, r.buf(0, 512), r.buf(2048, 512), c), true));
  CHECK(c.status.has_value());
  CHECK(same(r, 0, 2048, 512));
  CHECK(r.last.polls <= 3u);
  CHECK(!r.model.irq());
  CHECK_EQ(r.model.read(designware::axi_regs::channel_base + 2 * 0x100 +
                        designware::axi_regs::intsignal_ena),
           0u);
}

TEST_CASE("dma: a block past max_block_items is split into chained items, each written back") {
  rig r({.max_block_items = 64});
  auto q = r.queue(1);
  r.fill(0, 1024, 1); // 256 words: four items of 64
  designware::dma_completion c;
  CHECK(r.run(q, copy_into(q, r.buf(0, 1024), r.buf(8192, 1024), c)));
  CHECK(c.status.has_value());
  CHECK(same(r, 0, 8192, 1024));
  CHECK_EQ(r.model.fetches, 4u);
  const auto items = r.items(1, 4);
  for (const auto& it : items)
    CHECK_EQ(it.ctl_hi & designware::axi_regs::ctl_h_lli_valid, 0u);
  CHECK((items[3].ctl_hi & designware::axi_regs::ctl_h_lli_last) != 0);
  CHECK_EQ(items[3].llp, 0u);
  CHECK_EQ(items[0].llp, mem_bus + 1 * items_per_channel * 64 + 64);
}

TEST_CASE("dma: an odd-sized copy moves bytes") {
  rig r;
  auto q = r.queue(0);
  r.fill(1, 37, 5);
  designware::dma_completion c;
  CHECK(r.run(q, copy_into(q, r.buf(1, 37), r.buf(1001, 37), c)));
  CHECK(c.status.has_value());
  CHECK(same(r, 1, 1001, 37));
  CHECK_EQ(r.model.items_moved, 37u);
}

TEST_CASE("dma: a queue config valid() refuses makes every transfer invalid_argument") {
  using designware::dma_queue_config;
  CHECK(dma_queue_config{}.valid());
  CHECK(!dma_queue_config{.min_bytes_per_second = 0}.valid());
  CHECK(!dma_queue_config{.slack = time::milliseconds(-1)}.valid());
  CHECK(!dma_queue_config{.poll_every = time::duration::zero()}.valid());
  CHECK(!dma_queue_config{.priority = 8}.valid());
  rig r;
  auto q = r.queue(0, {.min_bytes_per_second = 0});
  designware::dma_completion c;
  CHECK(r.run(q, copy_into(q, r.buf(0, 64), r.buf(512, 64), c)));
  CHECK_EQ(err(c.status), dma_error::invalid_argument);
  CHECK_EQ(r.model.enables[0], 0u);
}

TEST_CASE("dma: refusals: empty, sizes that differ, widths, bursts, too many items, busy") {
  rig r({.max_block_items = 16});
  auto q = r.queue(0);
  designware::dma_completion c;
  CHECK(r.run(q, copy_into(q, r.buf(0, 64), r.buf(512, 32), c)));
  CHECK_EQ(err(c.status), dma_error::invalid_argument);
  CHECK(c.buffer && c.destination);
  designware::dma_peripheral odd = tx_end;
  odd.width_bytes = 3;
  CHECK(r.run(q, send_to(q, r.buf(0, 12), odd, c)));
  CHECK_EQ(err(c.status), dma_error::unsupported);
  odd = tx_end;
  odd.burst = 5;
  CHECK(r.run(q, send_to(q, r.buf(0, 12), odd, c)));
  CHECK_EQ(err(c.status), dma_error::unsupported);
  odd = tx_end;
  odd.handshake = 64;
  CHECK(r.run(q, send_to(q, r.buf(0, 12), odd, c)));
  CHECK_EQ(err(c.status), dma_error::unsupported);
  // 16 items of 16 words is 1 KiB; one byte more than the channel's items carry.
  CHECK(r.run(q, copy_into(q, r.buf(0, 1028), r.buf(2048, 1028), c)));
  CHECK_EQ(err(c.status), dma_error::unsupported);
  CHECK_EQ(r.model.enables[0], 0u); // nothing reached the engine
  CHECK_EQ(r.domain.maps, r.domain.unmaps);
  // A channel running is busy for another begin.
  auto ch = r.dmac.claim(5, r.items(5));
  REQUIRE(ch.has_value());
  const designware::dma_block b{mem_bus + data_at, mem_bus + data_at + 4096, 64};
  const designware::dma_plan plan{.blocks = std::span(&b, 1)};
  designware::dma_plan prio = plan;
  prio.priority = 8;
  CHECK_EQ(err(ch->begin(prio)), dma_error::unsupported);
  const designware::dma_block skew{mem_bus + data_at + 2, mem_bus + data_at + 4096, 64};
  CHECK_EQ(err(ch->begin({.blocks = std::span(&skew, 1)})), dma_error::unsupported);
  const designware::dma_block none{mem_bus + data_at, mem_bus + data_at + 4096, 0};
  CHECK_EQ(err(ch->begin({.blocks = std::span(&none, 1)})), dma_error::invalid_argument);
  CHECK_EQ(err(ch->begin({})), dma_error::invalid_argument);
  CHECK_EQ(r.model.enables[5], 0u);
  REQUIRE(ch->begin(plan).has_value());
  CHECK_EQ(err(ch->begin(plan)), dma_error::busy);
}

TEST_CASE(
    "dma: to a peripheral, paced by its handshake, in bursts and singles, never overflowing") {
  rig r;
  auto q = r.queue(3);
  for (std::uint32_t i = 0; i < 64; ++i)
    std::memcpy(r.at(4 * i), &i, 4);
  designware::dma_completion c;
  r.per.burst = 4;
  CHECK(r.run(q, send_to(q, r.buf(0, 4 * 63), tx_end, c))); // 63 words: 15 bursts, 3 singles
  CHECK(c.status.has_value());
  CHECK_EQ(c.transferred, 4u * 63);
  CHECK_EQ(r.per.sunk_n, 63u);
  for (std::uint32_t i = 0; i < 63 && i < r.per.sunk_n; ++i)
    CHECK_EQ(r.per.sunk[i], i);
  CHECK_EQ(r.per.overflows, 0u);
  CHECK(r.model.transactions >= 15u + 3u);
  // Paced: the FIFO drains one word a microsecond.
  CHECK(r.model.clock.at >= time::instant{} + time::microseconds(63 - 8));
}

TEST_CASE("dma: from a peripheral, paced by its handshake, with no read of an empty FIFO") {
  rig r({.interrupts = true});
  auto q = r.queue(4);
  designware::dma_completion c;
  r.per.start_rx(30);
  CHECK(r.run(q, take_from(q, r.buf(0, 4 * 30), rx_end, c), true));
  CHECK(c.status.has_value());
  CHECK_EQ(c.transferred, 120u);
  CHECK_EQ(r.per.underflows, 0u);
  for (std::uint32_t i = 0; i < 30; ++i) {
    std::uint32_t v = 0;
    std::memcpy(&v, r.at(4 * i), 4);
    CHECK_EQ(v, 0x100u + i);
  }
}

TEST_CASE("dma: an engine error is fault with what moved, and the next transfer works") {
  rig r;
  auto q = r.queue(0);
  r.model.fault[0].error_after = 10;
  r.fill(0, 256, 2);
  designware::dma_completion c;
  CHECK(r.run(q, copy_into(q, r.buf(0, 256), r.buf(1024, 256), c)));
  CHECK_EQ(err(c.status), dma_error::fault);
  CHECK_EQ(c.transferred, 40u);
  CHECK_EQ(q.stats().faults, 1u);
  CHECK_EQ(r.dmac.stats().faults, 1u);
  CHECK(c.buffer && c.destination);
  CHECK(r.run(q, copy_into(q, r.buf(0, 256), r.buf(1024, 256), c)));
  CHECK(c.status.has_value());
  CHECK(same(r, 0, 1024, 256));
  CHECK_EQ(r.domain.maps, r.domain.unmaps);
}

TEST_CASE("dma: a destination the engine cannot reach is fault") {
  rig r;
  auto ch = r.dmac.claim(0, r.items(0));
  REQUIRE(ch.has_value());
  const designware::dma_block b{mem_bus + data_at, 0x9000'0000, 64};
  const auto t = ch->begin({.blocks = std::span(&b, 1)});
  REQUIRE(t.has_value());
  r.model.advance_to(time::instant{} + time::microseconds(10));
  const auto s = ch->check(*t);
  CHECK(s.state == dma_state::failed);
  CHECK(s.error == dma_error::fault);
  CHECK_EQ(s.transferred, 0u);
  CHECK(!ch->running());
  // Seen once, kept for the generation.
  CHECK(ch->check(*t).state == dma_state::failed);
}

TEST_CASE("dma: a stalled transfer times out with what moved and the channel stops") {
  rig r;
  auto q = r.queue(0, {.min_bytes_per_second = 1'000'000, .slack = time::microseconds(50)});
  r.per.asserts = false; // the peripheral never asks
  designware::dma_completion c;
  CHECK(r.run(q, send_to(q, r.buf(0, 64), tx_end, c)));
  CHECK_EQ(err(c.status), dma_error::timeout);
  CHECK_EQ(c.transferred, 0u);
  CHECK_EQ(q.stats().timeouts, 1u);
  CHECK(!r.model.running(0));
  CHECK(c.buffer);
  CHECK(r.model.clock.at >= time::instant{} + time::microseconds(64 + 50));
}

TEST_CASE("dma: a cancel stops the transfer in flight and reports what moved") {
  rig r;
  auto q = r.queue(0);
  io::cancel_source cancel;
  designware::dma_completion c;
  vtr::start_detached(send_to(q, r.buf(0, 400), tx_end, c, cancel.token()));
  // Let 20 words go, then cancel.
  for (int i = 0; i < 2000 && r.per.sunk_n < 20; ++i) {
    q.poll();
    r.sim.advance_to(r.model.clock.at + time::nanoseconds(100));
  }
  cancel.request_cancel();
  q.poll();
  CHECK_EQ(err(c.status), dma_error::canceled);
  CHECK(!r.model.running(0));
  CHECK_EQ(c.transferred, 4u * static_cast<std::uint32_t>(r.per.sunk_n));
  CHECK(c.transferred < 400u);
  CHECK_EQ(r.per.overflows, 0u);
  CHECK(c.buffer);
  CHECK_EQ(r.domain.maps, r.domain.unmaps);
}

TEST_CASE("dma: a queued transfer canceled never starts") {
  rig r;
  auto q = r.queue(0);
  io::cancel_source cancel;
  designware::dma_completion first, second;
  r.per.asserts = false;
  vtr::start_detached(send_to(q, r.buf(0, 64), tx_end, first));
  vtr::start_detached(send_to(q, r.buf(64, 64), tx_end, second, cancel.token()));
  q.poll();
  cancel.request_cancel();
  q.poll();
  CHECK_EQ(err(second.status), dma_error::canceled);
  CHECK_EQ(r.model.enables[0], 1u);
  CHECK(second.buffer);
}

TEST_CASE("dma: a cancel makes poll() due, of a queued transfer and of the one in flight") {
  designware::axi_dmac_config by_line;
  by_line.interrupts = true; // so that next_due() is the bound, not the next look
  rig r(by_line);
  auto q = r.queue(0);
  io::cancel_source cancel_first, cancel_second;
  designware::dma_completion first, second;
  r.per.asserts = false;
  vtr::start_detached(send_to(q, r.buf(0, 64), tx_end, first, cancel_first.token()));
  vtr::start_detached(send_to(q, r.buf(64, 64), tx_end, second, cancel_second.token()));
  q.poll();
  CHECK(q.next_due() > r.model.clock.at);
  cancel_second.request_cancel();
  CHECK(q.next_due() <= r.model.clock.at);
  q.poll();
  CHECK_EQ(err(second.status), dma_error::canceled);
  CHECK(q.next_due() > r.model.clock.at); // the one in flight goes on
  cancel_first.request_cancel();
  CHECK(q.next_due() <= r.model.clock.at);
  q.poll();
  CHECK_EQ(err(first.status), dma_error::canceled);
  CHECK(q.next_due() == time::instant::max());
}

TEST_CASE("dma: not coherent, a destination that shares a cache line is refused, a source not") {
  using line_dmac = designware::axi_dmac<axi_dmac_model::bus, line_domain>;
  rig r;
  line_domain domain;
  domain.base = r.mem.data();
  line_dmac dmac(axi_dmac_model::bus(r.model), domain, {});
  REQUIRE(dmac.start().has_value());
  auto claimed = dmac.claim(0, r.items(0));
  REQUIRE(claimed.has_value());
  designware::axi_dma_queue<line_dmac, vclock> q(std::move(*claimed), r.model.clock, {});
  const auto held = domain.maps; // the items'
  r.fill(8, 40, 3);
  // Refused at once, with both leases back: the last line shared, then the first.
  for (const std::size_t at : {512u, 520u}) {
    designware::dma_completion c;
    vtr::start_detached(copy_into(q, r.buf(8, at == 512 ? 40 : 56), // 520 + 56: a line's end
                                  r.buf(at, at == 512 ? 40 : 56), c));
    CHECK_EQ(err(c.status), dma_error::unsupported);
    CHECK(c.buffer && c.destination);
    vtr::start_detached(take_from(q, r.buf(at, at == 512 ? 40 : 56), rx_end, c));
    CHECK_EQ(err(c.status), dma_error::unsupported);
    CHECK(c.buffer);
  }
  CHECK_EQ(domain.maps, held);
  // A lease that holds the rest of its lines, from a source that does not.
  lease whole = lease::borrow(std::span<std::byte>(r.at(512), 64));
  whole.clear(8);
  whole.append(40);
  designware::dma_completion c;
  CHECK(drive(q, r.sim, copy_into(q, r.buf(8, 40), std::move(whole), c), false, &r.last));
  CHECK(c.status.has_value());
  CHECK(same(r, 8, 520, 40));
}

TEST_CASE("dma: a disable the channel ignores falls back to the abort") {
  rig r;
  auto q = r.queue(0);
  io::cancel_source cancel;
  designware::dma_completion c;
  r.per.asserts = false;
  r.model.fault[0].ignore_disable = true;
  vtr::start_detached(send_to(q, r.buf(0, 64), tx_end, c, cancel.token()));
  q.poll();
  cancel.request_cancel();
  q.poll();
  CHECK_EQ(err(c.status), dma_error::canceled);
  CHECK_EQ(r.dmac.stats().aborts, 1u);
  CHECK(!r.model.running(0));
  CHECK(!q.channel().wedged());
}

TEST_CASE("dma: a wedged channel completes fault, keeps the leases and refuses the next") {
  rig r;
  auto q = r.queue(0);
  io::cancel_source cancel;
  designware::dma_completion c;
  r.per.asserts = false;
  r.model.fault[0].ignore_disable = r.model.fault[0].ignore_abort = true;
  vtr::start_detached(send_to(q, r.buf(0, 64), tx_end, c, cancel.token()));
  q.poll();
  cancel.request_cancel();
  q.poll();
  CHECK_EQ(err(c.status), dma_error::fault);
  CHECK(!c.buffer); // the engine may still read it: the queue keeps it
  CHECK_EQ(q.stats().quarantined, 1u);
  CHECK_EQ(r.dmac.stats().wedged, 1u);
  CHECK(q.channel().wedged());
  CHECK_EQ(q.in_flight(), 1u);
  CHECK(r.run(q, send_to(q, r.buf(64, 64), tx_end, c)));
  CHECK_EQ(err(c.status), dma_error::fault);
  CHECK(c.buffer);
}

TEST_CASE("dma: an older ticket is stale and does not end the transfer that followed") {
  rig r;
  auto ch = r.dmac.claim(0, r.items(0));
  REQUIRE(ch.has_value());
  const designware::dma_block b{mem_bus + data_at, mem_bus + data_at + 4096, 64};
  const designware::dma_plan plan{.blocks = std::span(&b, 1)};
  const auto first = ch->begin(plan);
  REQUIRE(first.has_value());
  r.model.advance_to(time::instant{} + time::microseconds(10));
  CHECK(ch->check(*first).state == dma_state::done);
  r.per.asserts = false;
  const designware::dma_block slow{mem_bus + data_at, fifo_bus, 64, false, true};
  const auto second = ch->begin({.flow = designware::dma_flow::mem_to_peripheral,
                                 .handshake = tx_hs,
                                 .blocks = std::span(&slow, 1)});
  REQUIRE(second.has_value());
  CHECK(second->generation != first->generation);
  CHECK(ch->check(*first).state == dma_state::stale);
  CHECK(ch->stop(*first).state == dma_state::stale);
  CHECK(ch->running());
  CHECK(r.model.running(0));
  CHECK_EQ(r.dmac.stats().stale, 2u);
  CHECK(ch->stop(*second).state == dma_state::stopped);
}

TEST_CASE("dma: a dropped link is fault and the leases come back") {
  rig r;
  auto q = r.queue(0);
  designware::dma_completion c;
  r.per.asserts = false;
  vtr::start_detached(send_to(q, r.buf(0, 64), tx_end, c));
  q.poll();
  r.model.gone = true;
  q.poll();
  CHECK_EQ(err(c.status), dma_error::fault);
  CHECK(c.buffer);
  CHECK_EQ(r.dmac.stats().gone, 1u);
}

TEST_CASE("dma: an item without LLI_VALID is fault") {
  rig r;
  auto ch = r.dmac.claim(0, r.items(0));
  REQUIRE(ch.has_value());
  const designware::dma_block b{mem_bus + data_at, mem_bus + data_at + 4096, 64};
  const auto t = ch->begin({.blocks = std::span(&b, 1)});
  REQUIRE(t.has_value());
  r.items(0)[0].ctl_hi &= ~designware::axi_regs::ctl_h_lli_valid;
  r.model.advance_to(time::instant{} + time::microseconds(10));
  CHECK(ch->check(*t).state == dma_state::failed);
}

TEST_CASE("dma: DMA_TFR with the enable still set stops the channel before it reports done") {
  rig r;
  r.model.fault[0].hold_enable = true;
  auto q = r.queue(0);
  designware::dma_completion c;
  r.fill(0, 128, 9);
  CHECK(r.run(q, copy_into(q, r.buf(0, 128), r.buf(1024, 128), c)));
  CHECK(c.status.has_value());
  CHECK(!r.model.running(0)); // disabled by the driver, not left enabled
  r.model.fault[0].hold_enable = false;
  CHECK(r.run(q, copy_into(q, r.buf(0, 128), r.buf(2048, 128), c)));
  CHECK(c.status.has_value());
  CHECK(same(r, 0, 2048, 128));
  CHECK_EQ(r.model.violations(), 0u);
}

TEST_CASE("dma: the enable follows a store barrier, and no register is written while it runs") {
  rig r;
  auto q = r.queue(0);
  designware::dma_completion c;
  for (int i = 0; i < 3; ++i)
    CHECK(r.run(q, copy_into(q, r.buf(0, 128), r.buf(1024, 128), c)));
  CHECK_EQ(r.model.enables[0], 3u);
  CHECK_EQ(r.model.unordered, 0u);
  CHECK_EQ(r.model.config_live, 0u);
}

TEST_CASE("dma: the decoders: all ones is gone, progress never passes the total") {
  using designware::axi_lli;
  CHECK(designware::decode_intstatus(0xffff'ffffu).gone);
  CHECK(designware::decode_intstatus(designware::axi_regs::int_dma_tfr).done);
  CHECK(designware::decode_intstatus(1u << 7).error);
  CHECK(!designware::decode_intstatus(designware::axi_regs::int_block_tfr).error);
  std::array<axi_lli, 3> chain{};
  for (auto& it : chain) {
    it.block_ts = 15;
    it.ctl_hi = designware::axi_regs::ctl_h_lli_valid;
  }
  CHECK_EQ(designware::chain_progress(chain, 4, 3, 192), 12u);
  chain[0].ctl_hi = 0;
  CHECK_EQ(designware::chain_progress(chain, 4, 5, 192), 64u + 20u);
  CHECK_EQ(designware::chain_progress(chain, 4, 99, 192), 128u); // capped at the item
  chain[1].ctl_hi = chain[2].ctl_hi = 0;
  CHECK_EQ(designware::chain_progress(chain, 4, 0, 100), 100u); // capped at the total
  CHECK_EQ(designware::msize_code(1), 0);
  CHECK_EQ(designware::msize_code(4), 1);
  CHECK_EQ(designware::msize_code(1024), 9);
  CHECK_EQ(designware::msize_code(2), -1);
}

TEST_CASE("dma: releasing a running channel stops it") {
  rig r;
  auto ch = r.dmac.claim(0, r.items(0));
  REQUIRE(ch.has_value());
  r.per.asserts = false;
  const designware::dma_block slow{mem_bus + data_at, fifo_bus, 64, false, true};
  REQUIRE(ch->begin({.flow = designware::dma_flow::mem_to_peripheral,
                     .handshake = tx_hs,
                     .blocks = std::span(&slow, 1)})
              .has_value());
  CHECK(r.model.running(0));
  *ch = {};
  CHECK(!r.model.running(0));
  CHECK_EQ(r.domain.maps, r.domain.unmaps);
}
