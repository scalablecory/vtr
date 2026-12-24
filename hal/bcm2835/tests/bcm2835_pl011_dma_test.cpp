// The PL011's DMA: arm::pl011::port with pl011_dma moving its bytes, against the PL011's
// register model (vtr/arm/testing/pl011_model.hpp) and the engine's (dma_model.hpp) with
// memory that is not coherent. Two ports wired to each other pass the shared byte stream
// contract, polled only when a line fires, on a kick or at next_due(). Then what the contract
// does not reach: the quiet line that is not polled, errors in their place, a ring that
// filled, what each stop leaves behind, and memory the engine may still write.
#include "thrown_by.hpp"

#include <concepts>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vtr/arm/testing/pl011_model.hpp>
#include <vtr/bcm2835/pl011_dma.hpp>
#include <vtr/bcm2835/testing/dma_model.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/io/testing/stream_contract.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using arm::testing::pl011_model;
using bcm2835::testing::thrown_by;

namespace {

constexpr std::size_t arena = 64 * 1024;
using mem_t = bcm2835::testing::coherence_model<arena>;
using engine_t = bcm2835::testing::dma_model<arena>;
mem_t g_mem;

struct arena_memory { // physical memory from 0, behind a cache
  static constexpr bool coherent = false;
  static phys_addr phys_of(const void* p) noexcept { return phys_addr{g_mem.offset_of(p)}; }
  static void clean(std::span<const std::byte> s) noexcept { g_mem.clean(s); }
  static void invalidate(std::span<const std::byte> s) noexcept { g_mem.invalidate(s); }
};
struct domain_t : machine::linear_dma_domain<arena_memory> {
  domain_t() : linear_dma_domain({phys_addr{0}, dma_addr{bcm2835::testing::pi3_bus_base}, arena}) {}
};

// Both blocks' registers behind one bus type.
class any_bus {
public:
  template <class Space>
    requires(!std::same_as<Space, any_bus>)
  explicit any_bus(Space& space) noexcept
      : space_(&space), read_([](void* s, std::uint32_t off) noexcept {
          return static_cast<Space*>(s)->bus().template read<std::uint32_t>(off);
        }),
        write_([](void* s, std::uint32_t off, std::uint32_t v) noexcept {
          static_cast<Space*>(s)->bus().template write<std::uint32_t>(off, v);
        }) {}
  template <class T>
  T read(std::uint32_t off) const noexcept {
    return static_cast<T>(read_(space_, off));
  }
  template <class T>
  void write(std::uint32_t off, T v) const noexcept {
    write_(space_, off, static_cast<std::uint32_t>(v));
  }

private:
  void* space_;
  std::uint32_t (*read_)(void*, std::uint32_t) noexcept;
  void (*write_)(void*, std::uint32_t, std::uint32_t) noexcept;
};

template <bool Interrupts>
using port_of = bcm2835::pl011_dma_port<any_bus, domain_t, bcm2835::testing::vclock, Interrupts>;
using device_t = bcm2835::pl011_dma<any_bus, domain_t, bcm2835::testing::vclock>;

constexpr std::uint32_t pi3_mask = 0x7f35; // the Pi 3 firmware's brcm,dma-channel-mask
constexpr std::int64_t char_ns = 86'805;   // 115200 baud
constexpr std::uint32_t ring_bytes = 1024, staging_bytes = 256; // 256 and 48 characters

bcm2835::pl011_dma_config first_uart() {
  return {.tx_channel = 4, .rx_channel = 5, .channel_mask = pi3_mask};
}
bcm2835::pl011_dma_config second_uart() {
  return {.tx_channel = 8,
          .rx_channel = 9,
          .channel_mask = pi3_mask,
          .data = dma_addr{0x7e201600},
          .tx_dreq = 2,
          .rx_dreq = 3};
}

// Two UARTs on one engine, each other's far end.
struct board {
  engine_t engine{g_mem};
  pl011_model uarts[2];
  int released = 0;
  board() {
    g_mem.cpu.fill(std::byte{0});
    g_mem.sync();
    engine.dreq_word_ns = 5'000;
    for (int i = 0; i < 2; ++i) {
      uarts[i].peer = &uarts[1 - i];
      uarts[i].step_on_fr = false;
    }
    engine.wired = {this,
                    [](void* b, std::uint32_t line) noexcept {
                      const auto& u = static_cast<board*>(b)->uarts;
                      return line == 12   ? u[0].tx_request()
                             : line == 14 ? u[0].rx_request()
                             : line == 2  ? u[1].tx_request()
                                          : line == 3 && u[1].rx_request();
                    },
                    [](void* b, std::uint32_t at) noexcept {
                      return static_cast<board*>(b)->at(at).bus().read<std::uint32_t>(0);
                    },
                    [](void* b, std::uint32_t at, std::uint32_t v) noexcept {
                      static_cast<board*>(b)->at(at).bus().write<std::uint32_t>(0, v);
                    }};
  }
  pl011_model& at(std::uint32_t address) noexcept { return uarts[address == 0x7e201600 ? 1 : 0]; }
  lease memory(std::size_t where, std::uint32_t bytes) noexcept {
    return {g_mem.cpu.data() + where, bytes,
            [](void* count, std::byte*) noexcept { ++*static_cast<int*>(count); }, &released};
  }
  // A character's time on both lines.
  void pass() noexcept {
    uarts[0].step();
    uarts[1].step();
    engine.advance_to(engine.clock.t + time::nanoseconds(char_ns));
  }
  [[nodiscard]] unsigned misuse() const noexcept {
    return uarts[0].misuse + uarts[1].misuse + engine.violations;
  }
};

// Both UARTs as ports, polled as a composition would.
template <bool Interrupts>
struct port_pair : board {
  using port_t = port_of<Interrupts>;
  using stream_type = typename port_t::stream;
  domain_t domain;
  port_t a{std::in_place,
           time::clock_ref(engine.clock),
           any_bus(uarts[0].s),
           any_bus(engine.s),
           domain,
           engine.clock,
           memory(0, ring_bytes),
           memory(4096, staging_bytes),
           first_uart()};
  port_t b{std::in_place,
           time::clock_ref(engine.clock),
           any_bus(uarts[1].s),
           any_bus(engine.s),
           domain,
           engine.clock,
           memory(8192, ring_bytes),
           memory(12288, staging_bytes),
           second_uart()};
  fixed_buffer_pool<2048, 64> pool;
  bool kicked = false;
  std::uint64_t polls = 0;
  port_pair() {
    (void)a.open(48'000'000, 115200);
    (void)b.open(48'000'000, 115200);
    const auto kick = [](void* c) noexcept { static_cast<port_pair*>(c)->kicked = true; };
    a.set_kick(kick, this);
    b.set_kick(kick, this);
  }
  task<std::pair<stream_type, stream_type>> connect() {
    co_return std::pair{a.connect(), b.connect()};
  }
  lease buffer() { return pool.try_acquire(); }
  std::size_t buffers_free() const noexcept { return pool.available(); }
  void service(port_t& port, const pl011_model& uart, unsigned tx_line, bool kick) {
    const bool fires = (uart.raw_status() & uart.reg(0x038)) != 0 || engine.line(tx_line);
    if (!fires && !kick && engine.clock.t < port.next_due())
      return;
    ++polls;
    port.poll();
  }
  void step() {
    pass();
    const bool kick = std::exchange(kicked, false);
    service(a, uarts[0], 20, kick);
    service(b, uarts[1], 24, kick);
  }
  template <class Until>
  bool run_until(Until until, int limit = 200'000) {
    for (int i = 0; i < limit && !until(); ++i)
      step();
    return until();
  }
  bool run(task<void> work) {
    struct hook_t : detached_hook {
      bool done = false;
    } hook;
    hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
    start_detached(std::move(work), &hook);
    return run_until([&] { return hook.done; }, 4'000'000);
  }
};

template <class Stream>
task<void> send_text(Stream& to, lease buffer, std::string_view text) {
  std::memcpy(buffer.append(static_cast<std::uint32_t>(text.size())).data(), text.data(),
              text.size());
  (void)co_await io::write_all(to, std::move(buffer));
}
// Reads until `count` bytes, or the end of the stream.
template <class Stream>
task<void> read_text(Stream& from, fixed_buffer_pool<2048, 64>& pool, std::size_t count,
                     std::string& out) {
  while (out.size() < count) {
    auto got = co_await from.read(pool.try_acquire());
    if (!got.status || *got.status == 0)
      co_return;
    const auto bytes = got.buffer.bytes();
    out.append(reinterpret_cast<const char*>(bytes.data()), bytes.size());
  }
}
std::string letters(std::size_t count) {
  std::string text;
  for (std::size_t i = 0; i < count; ++i)
    text += static_cast<char>('a' + (i * 7 + i / 26) % 26);
  return text;
}

template <bool Interrupts>
void contract(bool lose_interrupts) {
  for (const char* name : io::testing::stream_case_names) {
    auto f = std::make_unique<port_pair<Interrupts>>();
    f->engine.lose_interrupts = lose_interrupts;
    const auto r = io::testing::run_stream_case(*f, name);
    if (!r.ok())
      std::fprintf(stderr, "  stream case %s failed at line %d: %s\n", r.suite_case, r.line,
                   r.expr);
    CHECK(r.ok());
    CHECK_EQ(f->misuse(), 0u);
    CHECK_EQ(f->a.counters().errors + f->b.counters().errors, 0u);
    CHECK_EQ(f->a.counters().overruns + f->b.counters().overruns, 0u);
  }
}

} // namespace

TEST_CASE("bcm2835 pl011 dma: the byte stream contract, polled when lines fire and when due") {
  contract<true>(false);
}
TEST_CASE("bcm2835 pl011 dma: the byte stream contract with the engine's interrupts lost") {
  contract<true>(true);
}
TEST_CASE("bcm2835 pl011 dma: the byte stream contract with no interrupt from the engine") {
  contract<false>(false);
}

TEST_CASE("bcm2835 pl011 dma: a quiet line is not polled, and its next character is read") {
  auto f = std::make_unique<port_pair<true>>();
  auto s = f->a.connect(), far = f->b.connect();
  std::string got;
  for (int round = 1; round <= 3; ++round) {
    const std::string text = letters(static_cast<std::size_t>(round));
    got.clear();
    CHECK(f->run(send_text(far, f->buffer(), text)));
    CHECK(f->run(read_text(s, f->pool, text.size(), got)));
    CHECK(got == text);
    for (int i = 0; i < 100; ++i)
      f->step();
    CHECK(f->a.next_due() == time::instant::max());
    CHECK(f->b.next_due() == time::instant::max());
    const std::uint64_t polls = f->polls;
    for (int i = 0; i < 1000; ++i)
      f->step();
    CHECK_EQ(f->polls, polls);
    CHECK_EQ(f->a.device().stats().wakes, static_cast<std::uint64_t>(round));
  }
  CHECK_EQ(f->misuse(), 0u);
}

TEST_CASE("bcm2835 pl011 dma: errors and a BREAK are found in their place among the bytes") {
  auto f = std::make_unique<port_pair<true>>();
  auto s = f->a.connect();
  std::string got;
  for (const std::uint32_t v : {std::uint32_t{'o'}, 'x' | arm::pl011::dr_fe, std::uint32_t{'k'},
                                'y' | arm::pl011::dr_pe, arm::pl011::dr_be, std::uint32_t{'z'}})
    f->uarts[0].receive(static_cast<std::uint16_t>(v));
  CHECK(f->run(read_text(s, f->pool, 100, got))); // ends at the BREAK
  CHECK(got == "ok");
  CHECK_EQ(f->a.counters().errors, 2u);
  CHECK_EQ(f->a.counters().breaks, 1u);
  CHECK_EQ(f->a.counters().after_eof, 1u);
}

TEST_CASE("bcm2835 pl011 dma: poll() service_slack() late loses nothing") {
  auto f = std::make_unique<port_pair<true>>();
  auto s = f->a.connect(), far = f->b.connect();
  const std::string text = letters(900);
  std::string got;
  start_detached(send_text(far, f->buffer(), text));
  start_detached(read_text(s, f->pool, text.size(), got));
  // b is served on time; a only when the slack has passed.
  time::instant due = time::instant::max();
  for (int i = 0; i < 20'000 && got.size() < text.size(); ++i) {
    f->pass();
    f->service(f->b, f->uarts[1], 24, std::exchange(f->kicked, false));
    const bool rings = (f->uarts[0].raw_status() & f->uarts[0].reg(0x038)) != 0;
    const time::instant next = rings ? f->engine.clock.t : f->a.next_due();
    if (f->engine.clock.t < next)
      continue;
    if (!rings && due == time::instant::max())
      due = next + f->a.device().service_slack();
    if (rings || f->engine.clock.t >= due) {
      f->a.poll();
      due = time::instant::max();
    }
  }
  CHECK(got == text);
  CHECK_EQ(f->a.counters().overruns, 0u);
  CHECK_EQ(f->misuse(), 0u);
  CHECK(f->a.device().service_slack() > time::milliseconds(15));
}

TEST_CASE("bcm2835 pl011 dma: a ring that filled is one overrun, and what follows is whole") {
  auto f = std::make_unique<port_pair<true>>();
  auto s = f->a.connect(), far = f->b.connect();
  std::string got;
  CHECK(f->run(send_text(far, f->buffer(), "x")));
  CHECK(f->run(read_text(s, f->pool, 1, got))); // awake: the engine takes what comes
  for (const std::size_t burst : {std::size_t{256}, std::size_t{300}, std::size_t{700}}) {
    const std::uint64_t laps = f->a.device().stats().laps;
    const std::uint64_t overruns = f->a.counters().overruns;
    // Awake, then not polled while more than the ring holds arrives.
    got.clear();
    CHECK(f->run(send_text(far, f->buffer(), "wake")));
    CHECK(f->run(read_text(s, f->pool, 4, got)));
    CHECK(f->a.next_due() < time::instant::max());
    start_detached(send_text(far, f->buffer(), letters(burst)));
    for (int i = 0; i < 1000; ++i) {
      f->pass();
      f->service(f->b, f->uarts[1], 24, std::exchange(f->kicked, false));
    }
    f->a.poll();
    CHECK_EQ(f->a.device().stats().laps, laps + 1);
    CHECK_EQ(f->a.counters().overruns, overruns + 1);
    got.clear();
    CHECK(f->run(send_text(far, f->buffer(), "after")));
    CHECK(f->run(read_text(s, f->pool, 5, got)));
    CHECK(got == "after");
  }
  CHECK_EQ(f->misuse(), 0u);
}

TEST_CASE("bcm2835 pl011 dma: a transmitter that flow control holds is waited for") {
  auto f = std::make_unique<port_pair<true>>();
  auto s = f->a.connect(), far = f->b.connect();
  const std::string text = letters(400);
  std::string got;
  start_detached(send_text(s, f->buffer(), text));
  // The far end is not served: its FIFO fills, then this one's.
  for (int i = 0; i < 3000; ++i) {
    f->pass();
    f->service(f->a, f->uarts[0], 20, std::exchange(f->kicked, false));
  }
  CHECK_EQ(f->uarts[1].rx.size(), std::size_t{pl011_model::depth});
  CHECK(f->a.next_due() <= f->engine.clock.t + time::milliseconds(1));
  CHECK(f->a.next_due() > f->engine.clock.t); // looked at in turns, not at every step
  CHECK(f->run(read_text(far, f->pool, text.size(), got)));
  CHECK(got == text);
  CHECK_EQ(f->misuse(), 0u);
}

TEST_CASE("bcm2835 pl011 dma: a port nobody reads holds the far end back and loses nothing") {
  auto f = std::make_unique<port_pair<true>>();
  auto s = f->a.connect(), far = f->b.connect();
  const std::string text = letters(1500); // past the port's ring, the engine's and the FIFOs
  std::string got;
  start_detached(send_text(far, f->buffer(), text));
  for (int i = 0; i < 5000; ++i)
    f->step();
  CHECK_EQ(f->uarts[0].rx.size(), std::size_t{pl011_model::depth});
  CHECK(f->a.next_due() == time::instant::max()); // nothing to do until it is read
  CHECK(f->run(read_text(s, f->pool, text.size(), got)));
  CHECK(got == text);
  CHECK_EQ(f->a.counters().overruns, 0u);
  CHECK_EQ(f->misuse(), 0u);
}

TEST_CASE("bcm2835 pl011 dma: a port that was full hears the line again once it is read") {
  auto f = std::make_unique<port_pair<true>>();
  auto s = f->a.connect(), far = f->b.connect();
  const std::string text = letters(513); // one past the port's ring: the UART's FIFO is empty
  std::string got;
  start_detached(send_text(far, f->buffer(), text));
  for (int i = 0; i < 2000; ++i)
    f->step();
  CHECK(f->uarts[0].rx.empty());
  CHECK_EQ(f->a.counters().received, 512u);
  CHECK(f->run(read_text(s, f->pool, text.size(), got)));
  CHECK(got == text);
  for (int i = 0; i < 100; ++i)
    f->step();
  got.clear();
  start_detached(send_text(far, f->buffer(), "more"));
  start_detached(read_text(s, f->pool, 4, got));
  CHECK(f->run_until([&] { return got.size() == 4; }, 1000));
  CHECK_EQ(f->misuse(), 0u);
}

TEST_CASE("bcm2835 pl011 dma: an engine error restarts the ring, and drops one transmission") {
  auto f = std::make_unique<port_pair<true>>();
  auto s = f->a.connect(), far = f->b.connect();
  std::string got;
  // The ring's block is read again when the ring comes round: that read fails.
  start_detached(send_text(far, f->buffer(), letters(300)));
  start_detached(read_text(s, f->pool, 200, got));
  CHECK(f->run_until([&] { return got.size() > 100; }));
  // b's next transmit block would be the first read: let it go by.
  CHECK(f->run_until([&] { return f->engine.ch[5].len < 100; }));
  f->engine.read_error_next = true;
  CHECK(f->run_until([&] { return !f->engine.read_error_next; }));
  for (int i = 0; i < 1000; ++i)
    f->step();
  CHECK_EQ(f->a.device().stats().faults + f->b.device().stats().faults, 1u);
  // Both directions still work.
  got.clear();
  CHECK(f->run(send_text(s, f->buffer(), "ping")));
  CHECK(f->run(read_text(far, f->pool, 4, got)));
  CHECK(got == "ping");
  f->engine.read_error_next = true; // a's transmit block
  CHECK(f->run(send_text(s, f->buffer(), "lost")));
  for (int i = 0; i < 50; ++i)
    f->step();
  got.clear();
  CHECK(f->run(send_text(s, f->buffer(), "pong")));
  CHECK(f->run(read_text(far, f->pool, 4, got)));
  CHECK(got == "pong");
  CHECK_EQ(f->a.device().stats().faults + f->b.device().stats().faults, 2u);
  CHECK_EQ(f->misuse(), 0u);
}

TEST_CASE("bcm2835 pl011 dma: stop pauses both channels in mid stream, and open goes on") {
  auto f = std::make_unique<port_pair<true>>();
  {
    auto s = f->a.connect(), far = f->b.connect();
    std::string got;
    start_detached(send_text(s, f->buffer(), letters(400)));
    start_detached(send_text(far, f->buffer(), letters(400)));
    for (int i = 0; i < 100; ++i)
      f->step();
    f->a.stop();
    CHECK_EQ(f->uarts[0].reg(0x048), 0u);
    CHECK(!f->engine.running(4) && !f->engine.running(5));
    CHECK(f->a.next_due() == time::instant::max());
    const mem_t before = g_mem;
    for (int i = 0; i < 50; ++i)
      f->pass();
    CHECK(std::memcmp(before.ram.data(), g_mem.ram.data(), 8192) == 0);
    f->a.poll(); // what waited ends
  }
  f->b.stop();
  f->b.poll();
  f->uarts[0].rx.clear();
  f->uarts[1].rx.clear();
  f->uarts[0].tx.clear();
  f->uarts[1].tx.clear();
  CHECK(f->a.open(48'000'000, 115200) && f->b.open(48'000'000, 115200));
  auto s = f->a.connect(), far = f->b.connect();
  std::string got;
  CHECK(f->run(send_text(far, f->buffer(), "again")));
  CHECK(f->run(read_text(s, f->pool, 5, got)));
  CHECK(got == "again");
  CHECK_EQ(f->misuse(), 0u);
}

namespace {
// A device alone, and what a port would hand it.
struct bytes_in {
  std::string got;
  bool room() const noexcept { return got.size() < 100; }
  void put(std::uint8_t b) { got += static_cast<char>(b); }
  void mark_break() noexcept {}
};
struct bytes_out {
  std::string left;
  bool get(std::uint8_t& b) {
    if (left.empty())
      return false;
    b = static_cast<std::uint8_t>(left.front());
    left.erase(0, 1);
    return true;
  }
  bool waiting() const noexcept { return false; }
};
struct lone_device : board {
  domain_t domain;
  bytes_in in;
  bytes_out out;
  std::unique_ptr<device_t> make(const bcm2835::pl011_dma_config& config = first_uart()) {
    return std::make_unique<device_t>(any_bus(uarts[0].s), any_bus(engine.s), domain, engine.clock,
                                      memory(0, ring_bytes), memory(4096, staging_bytes), config);
  }
  // Receiving, with a word of the ring launched and not landed.
  void wedge_receive(device_t& device) {
    REQUIRE(device.open(48'000'000, 115200));
    uarts[0].receive('a');
    (void)device.service(in, out);
    engine.writes_stuck = true;
    pass();
    REQUIRE(engine.ch[5].late);
  }
  // Polled when the UART's line is high or poll() is due, for `characters`' time.
  void drive(device_t& device, int characters) {
    for (int i = 0; i < characters; ++i) {
      pass();
      if ((uarts[0].raw_status() & uarts[0].reg(0x038)) != 0 || engine.clock.t >= device.next_due())
        (void)device.service(in, out);
    }
  }
};
} // namespace

TEST_CASE("bcm2835 pl011 dma: a word that lands as the line goes quiet is read") {
  lone_device f;
  auto device = f.make();
  f.wedge_receive(*device);
  // The word is launched and not in the ring yet when the driver finds the line quiet.
  for (int i = 0; i < 200 && f.uarts[0].reg(0x048) != arm::pl011::dma_tx; ++i) {
    f.pass();
    if (f.engine.clock.t >= device->next_due())
      (void)device->service(f.in, f.out);
  }
  CHECK_EQ(f.uarts[0].reg(0x048), arm::pl011::dma_tx);
  CHECK(f.in.got.empty());
  f.engine.land_writes();
  f.drive(*device, 100);
  CHECK(f.in.got == "a");
  CHECK(device->next_due() == time::instant::max());
}

TEST_CASE("bcm2835 pl011 dma: a ring stopped by an error with writes out hears the line after") {
  lone_device f;
  auto device = f.make();
  f.wedge_receive(*device);
  f.engine.ch[5].cs |= bcm2835::dma_regs::cs_error;
  (void)device->service(f.in, f.out);
  CHECK(device->wedged());
  CHECK_EQ(device->stats().faults, 1u);
  f.drive(*device, 100);
  CHECK(device->wedged());
  f.engine.land_writes();
  f.drive(*device, 100);
  CHECK(!device->wedged());
  f.uarts[0].receive('b');
  f.drive(*device, 100);
  CHECK(f.in.got == "b");
  CHECK_EQ(f.misuse(), 0u);
}

TEST_CASE("bcm2835 pl011 dma: a stopped ring whose writes are out is left alone, then runs") {
  lone_device f;
  auto device = f.make();
  f.wedge_receive(*device);
  device->close();
  CHECK(device->wedged());
  CHECK_EQ(device->stats().stuck_writes, 1u);
  REQUIRE(device->open(48'000'000, 115200)); // the UART is; the ring waits
  for (int i = 0; i < 100; ++i) {
    f.pass();
    if (f.engine.clock.t >= device->next_due())
      (void)device->service(f.in, f.out);
  }
  CHECK(device->wedged());
  CHECK(!f.engine.running(5));
  CHECK(device->next_due() > f.engine.clock.t); // looked at in turns, not at every step
  CHECK(device->next_due() <= f.engine.clock.t + time::milliseconds(1));
  f.engine.land_writes();
  f.uarts[0].receive('b');
  for (int i = 0; i < 100; ++i) {
    f.pass();
    const bool rings = (f.uarts[0].raw_status() & f.uarts[0].reg(0x038)) != 0;
    if (rings || f.engine.clock.t >= device->next_due())
      (void)device->service(f.in, f.out);
  }
  CHECK(!device->wedged());
  CHECK(f.in.got == "b"); // not the word that landed late
  CHECK_EQ(f.misuse(), 0u);
}

TEST_CASE("bcm2835 pl011 dma: a transmission whose write is out keeps its words until it lands") {
  lone_device f;
  auto device = f.make();
  REQUIRE(device->open(48'000'000, 115200));
  f.out.left = "abc";
  CHECK_EQ(device->send(f.out), 3u);
  f.engine.writes_stuck = true;
  f.pass();
  REQUIRE(f.engine.ch[4].late);
  device->close();
  CHECK(device->wedged());
  REQUIRE(device->open(48'000'000, 115200));
  f.out.left = "de";
  CHECK_EQ(device->send(f.out), 0u); // the staging words are not free
  CHECK(!device->drained());
  CHECK(device->next_due() <= f.engine.clock.t + time::milliseconds(1));
  f.engine.land_writes();
  CHECK_EQ(device->send(f.out), 2u);
  CHECK(!device->wedged());
  CHECK_EQ(f.misuse(), 0u);
}

namespace {
// The polls a 40-character transmission took, polled only when the engine's line rises.
template <bool Interrupts>
unsigned polls_by_line_alone() {
  auto f = std::make_unique<port_pair<Interrupts>>();
  auto s = f->a.connect();
  start_detached(send_text(s, f->buffer(), letters(40)));
  f->a.poll();
  unsigned polls = 0;
  for (int i = 0; i < 100; ++i) {
    f->pass();
    if (f->engine.line(20)) {
      ++polls;
      f->a.poll();
    }
  }
  return polls;
}
} // namespace

TEST_CASE("bcm2835 pl011 dma: a transmission's end raises the channel's line when asked to") {
  CHECK_EQ(polls_by_line_alone<true>(), 1u); // raised once, and cleared by the poll
  CHECK_EQ(polls_by_line_alone<false>(), 0u);
}

TEST_CASE("bcm2835 pl011 dma: destroying it wedged leaks the ring and frees the rest") {
  for (const bool noticed : {true, false}) {
    lone_device f;
    auto device = f.make();
    f.wedge_receive(*device);
    if (noticed)
      device->close();
    device.reset();
    CHECK_EQ(f.released, 1); // the staging words
    CHECK(!f.engine.running(5));
    // A new device is refused while the write is out, its leases released.
    CHECK(thrown_by<vtr::io_failure>([&] { (void)f.make(); }) == bcm2835::error::stuck);
    CHECK_EQ(f.released, 3);
    // The control blocks were in the staging words: a paused channel does not read them.
    std::memset(g_mem.cpu.data() + 4096, 0xff, staging_bytes);
    g_mem.clean({g_mem.cpu.data() + 4096, staging_bytes});
    const std::uint64_t loaded = f.engine.blocks_loaded;
    f.engine.land_writes();
    f.pass();
    CHECK_EQ(f.engine.blocks_loaded, loaded);
    auto next = f.make();
    CHECK(next->open(48'000'000, 115200));
    CHECK_EQ(f.misuse(), 0u);
  }
}

TEST_CASE("bcm2835 pl011 dma: the constructor refuses what the engine cannot do") {
  lone_device f;
  using bcm2835::error;
  const auto refused = [&](auto change) {
    auto config = first_uart();
    change(config);
    return thrown_by<vtr::invalid_argument>([&] { (void)f.make(config); });
  };
  CHECK(refused([](auto& c) { c.rx_channel = c.tx_channel; }) == error::bad_config);
  CHECK(refused([](auto& c) { c.tx_channel = 15; }) == error::bad_config);
  CHECK(refused([](auto& c) { c.rx_channel = 15; }) == error::bad_config);
  CHECK(refused([](auto& c) { c.poll_every = {}; }) == error::bad_config);
  CHECK(refused([](auto& c) { c.tx_dreq = 32; }) == error::bad_config);
  CHECK(refused([](auto& c) { c.rx_dreq = 32; }) == error::bad_config);
  CHECK(refused([](auto& c) { c.rx_priority = 16; }) == error::bad_config);
  CHECK(first_uart().valid());
  for (const unsigned channel : {1u, 3u}) { // the firmware's
    auto config = first_uart();
    config.tx_channel = channel;
    CHECK(thrown_by<vtr::state_conflict>([&] { (void)f.make(config); }) == error::in_use);
    config = first_uart();
    config.rx_channel = channel;
    CHECK(thrown_by<vtr::state_conflict>([&] { (void)f.make(config); }) == error::in_use);
  }
  CHECK_EQ(f.engine.words, 0u);
}

TEST_CASE("bcm2835 pl011 dma: the constructor refuses memory it cannot use") {
  lone_device f;
  using bcm2835::error;
  const auto with = [&](std::size_t ring_at, std::uint32_t ring, std::size_t words_at,
                        std::uint32_t words) {
    return thrown_by<vtr::invalid_argument>([&] {
      device_t(any_bus(f.uarts[0].s), any_bus(f.engine.s), f.domain, f.engine.clock,
               f.memory(ring_at, ring), f.memory(words_at, words), first_uart());
    });
  };
  CHECK(with(32, 1024, 4096, 256) == error::bad_config); // not on a line
  CHECK(with(0, 1000, 4096, 256) == error::bad_config);  // not whole lines
  CHECK(with(0, 64, 4096, 256) == error::bad_config);    // one line
  CHECK(with(0, 1024, 4096, 64) == error::bad_config);   // no room beside the blocks
  static std::byte outside[256 + 64];
  std::byte* const aligned = outside + (64 - reinterpret_cast<std::uintptr_t>(outside) % 64) % 64;
  CHECK(thrown_by<vtr::invalid_argument>([&] {
          device_t(any_bus(f.uarts[0].s), any_bus(f.engine.s), f.domain, f.engine.clock,
                   f.memory(0, 1024), lease::borrow({aligned, 256}), first_uart());
        }) == error::bad_config); // memory the engine does not reach
  CHECK_EQ(f.engine.words, 0u);
}
