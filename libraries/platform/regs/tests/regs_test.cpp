// Register access through the simulated space: each policy's semantics, the fields of a
// mixed read-write register kept by modify(), faults for accesses hardware would refuse,
// and the traced and native buses.
#include <cstdint>
#include <cstring>
#include <vector>
#include <vtr/regs/regs.hpp>
#include <vtr/regs/sim.hpp>
#include <vtr/testing/error_texts.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr::regs;

namespace {
enum class speed : std::uint32_t { slow = 0, fast = 1, fastest = 3 };

// A small device: control (rw, with a self-clearing reset bit and a W1C error flag),
// status (W1C), data (rc: a FIFO pop), command (wo), id (ro), a 16-bit and a 64-bit one.
struct ctrl : reg<0x00, std::uint32_t, access::rw> {
  using enable = field<ctrl, 0, 1, access::rw, bool>;
  using rate = field<ctrl, 1, 2, access::rw, speed>;
  using reset = field<ctrl, 4, 1, access::sc>;
  using error = field<ctrl, 8, 1, access::w1c>;
  using count = field<ctrl, 16, 16>;
  using fields = field_list<enable, rate, reset, error, count>;
};
struct ctrl_unlisted : reg<0x00, std::uint32_t, access::rw> { // the same, fields not listed
  using enable = field<ctrl_unlisted, 0, 1, access::rw, bool>;
};
struct status : reg<0x04, std::uint32_t, access::w1c> {
  using rx = field<status, 0, 1>;
  using tx = field<status, 1, 1>;
};
struct data : reg<0x08, std::uint32_t, access::rc> {};
struct command : reg<0x0c, std::uint32_t, access::wo> {
  using op = field<command, 0, 8, access::rw>;
};
struct id : reg<0x10, std::uint32_t, access::ro> {};
struct narrow : reg<0x14, std::uint16_t, access::rw> {
  using all = field<narrow, 0, 16>;
};
struct wide : reg<0x18, std::uint64_t, access::rw> {
  using top = field<wide, 60, 4>;
};
struct doorbell : reg<0x20, std::uint32_t, access::w1s> {
  using ring0 = field<doorbell, 0, 1>;
};

using space = sim_space<16>;
void declare(space& s) {
  REQUIRE(s.add<ctrl>());
  REQUIRE(s.add<status>());
  REQUIRE(s.add<data>());
  REQUIRE(s.add<command>());
  REQUIRE(s.add<id>(0x1234));
  REQUIRE(s.add<narrow>());
  REQUIRE(s.add<wide>());
  REQUIRE(s.add<doorbell>());
}
} // namespace

TEST_CASE("regs: a value's fields are read and changed by name, other bits kept") {
  value<ctrl> v(0xffff0000u);
  v.set<ctrl::enable>(true).set<ctrl::rate>(speed::fastest);
  CHECK_EQ(v.raw(), 0xffff0007u);
  CHECK(v.get<ctrl::enable>());
  CHECK(v.get<ctrl::rate>() == speed::fastest);
  CHECK_EQ(v.get<ctrl::count>(), 0xffffu);
  CHECK_EQ(v.with<ctrl::count>(0x12345).raw(), 0x23450007u); // wider than the field: cut
  value<wide> w;
  w.set<wide::top>(0xf);
  CHECK_EQ(w.raw(), 0xf000000000000000ull);
  CHECK_EQ(narrow::all::mask, 0xffffu);
}

TEST_CASE("regs: read, write and modify a read-write register") {
  space s;
  declare(s);
  block b(s.bus());
  b.write<ctrl>(value<ctrl>().set<ctrl::count>(7));
  b.modify<ctrl>([](value<ctrl>& v) { v.set<ctrl::enable>(true); });
  CHECK_EQ(s.peek(ctrl::offset), (7u << 16) | 1u);
  b.set<ctrl::rate>(speed::fast);
  CHECK(b.get<ctrl::rate>() == speed::fast);
  CHECK_EQ(b.get<ctrl::count>(), 7u);
  CHECK_EQ(b.read<id>().raw(), 0x1234u);
  b.set<narrow::all>(0xbeef); // a field filling its register: one write, no read
  CHECK_EQ(s.peek(narrow::offset), 0xbeefu);
  CHECK_EQ(s.faults(), 0u);
}

TEST_CASE("regs: modify writes listed W1C and self-clearing fields back as 0") {
  // A read-modify-write that wrote back what it read would clear a pending error (W1C)
  // and start a reset that is still running (SC).
  space s;
  declare(s);
  block b(s.bus());
  s.poke(ctrl::offset, ctrl::error::mask | ctrl::reset::mask); // error pending, reset running
  b.set<ctrl::enable>(true);
  CHECK_EQ(s.peek(ctrl::offset) & ctrl::error::mask, ctrl::error::mask); // still pending
  CHECK(b.get<ctrl::enable>());
  // Unlisted, the same write-back clears the error: listing the fields is what keeps it.
  s.poke(ctrl::offset, ctrl::error::mask);
  b.set<ctrl_unlisted::enable>(true);
  // (The simulated register has ctrl's bit semantics: the 1 written back cleared it, as
  // on hardware.)
  CHECK_EQ(s.peek(ctrl::offset), 1u);
}

TEST_CASE("regs: clear writes one W1C field's bit only; trigger keeps the control bits") {
  space s;
  declare(s);
  block b(s.bus());
  s.raise(status::offset, status::rx::mask | status::tx::mask);
  b.clear<status::rx>();
  CHECK_EQ(s.peek(status::offset), status::tx::mask); // tx still pending
  b.write<ctrl>(value<ctrl>().set<ctrl::enable>(true).set<ctrl::count>(3));
  s.raise(ctrl::offset, ctrl::error::mask);
  b.trigger<ctrl::reset>();
  CHECK_EQ(s.peek(ctrl::offset) & ~ctrl::error::mask, (3u << 16) | 1u | ctrl::reset::mask);
  CHECK_EQ(s.peek(ctrl::offset) & ctrl::error::mask, ctrl::error::mask); // not cleared by it
  b.clear<ctrl::error>(); // a W1C field in a read-write register
  CHECK_EQ(s.peek(ctrl::offset) & ctrl::error::mask, 0u);
  CHECK_EQ(s.peek(ctrl::offset) & 1u, 1u); // enable kept
  b.trigger<doorbell::ring0>();
  CHECK_EQ(s.peek(doorbell::offset), 1u);
  CHECK_EQ(s.faults(), 0u);
}

TEST_CASE("regs: the simulated space applies a mixed register's bit semantics") {
  space s;
  declare(s);
  auto bus = s.bus();
  s.poke(ctrl::offset, ctrl::error::mask);
  bus.write<std::uint32_t>(ctrl::offset, 0); // 0 to a W1C bit: no effect
  CHECK_EQ(s.peek(ctrl::offset), ctrl::error::mask);
  bus.write<std::uint32_t>(ctrl::offset, ctrl::reset::mask | 6u); // SC set, plain bits
  CHECK_EQ(s.peek(ctrl::offset), ctrl::error::mask | ctrl::reset::mask | 6u);
  bus.write<std::uint32_t>(ctrl::offset, ctrl::error::mask); // W1C cleared; SC stays set
  CHECK_EQ(s.peek(ctrl::offset), ctrl::reset::mask);
}

TEST_CASE("regs: a read-to-clear register is consumed by its read") {
  space s;
  declare(s);
  block b(s.bus());
  s.poke(data::offset, 42);
  CHECK_EQ(b.read<data>().raw(), 42u);
  CHECK_EQ(b.read<data>().raw(), 0u);
}

namespace {
struct fifo {
  std::uint32_t items[4] = {10, 20, 30, 0};
  unsigned head = 0;
  std::vector<std::uint32_t> written;
  static std::uint64_t pop(void* c, space::slot&) noexcept {
    auto* f = static_cast<fifo*>(c);
    return f->items[f->head < 3 ? f->head++ : 3];
  }
  static void push(void* c, space::slot&, std::uint64_t v) noexcept {
    static_cast<fifo*>(c)->written.push_back(static_cast<std::uint32_t>(v));
  }
};
} // namespace

TEST_CASE("regs: device hooks model a FIFO read and a command written") {
  fifo f;
  space s;
  REQUIRE(s.add<data>(0, &fifo::pop, nullptr, &f));
  REQUIRE(s.add<command>(0, nullptr, &fifo::push, &f));
  block b(s.bus());
  CHECK_EQ(b.read<data>().raw(), 10u);
  CHECK_EQ(b.read<data>().raw(), 20u);
  b.set<command::op>(0x5a); // write-only register: written whole, never read
  CHECK_EQ(f.written.size(), 1u);
  CHECK_EQ(f.written[0], 0x5au);
  CHECK_EQ(s.faults(), 0u);
}

TEST_CASE("regs: the simulated space faults what hardware would refuse") {
  space s;
  declare(s);
  // Raw bus accesses, as a driver bypassing the types would make them.
  auto bus = s.bus();
  CHECK_EQ(bus.read<std::uint32_t>(0x40), 0xffffffffu); // nothing there: all ones
  CHECK_EQ(s.faults(), 1u);
  CHECK(s.first_fault().kind == fault_kind::unmapped);
  bus.write<std::uint8_t>(ctrl::offset, 1);  // wrong width
  bus.read<std::uint32_t>(command::offset);  // write-only
  bus.write<std::uint32_t>(id::offset, 0);   // read-only
  bus.write<std::uint32_t>(data::offset, 0); // read-to-clear: not writable
  CHECK_EQ(s.faults(), 5u);
  CHECK_EQ(bus.read<std::uint16_t>(ctrl::offset), 0xffffu); // half of a register
  CHECK_EQ(s.faults(), 6u);
  CHECK_EQ(s.peek(id::offset), 0x1234u);
  space full;
  for (std::uint32_t i = 0; i < 16; ++i)
    REQUIRE(full.add(i * 4, 4, access::rw));
  CHECK(!full.add(0, 4, access::rw)); // the offset is taken, which is said first
  const auto [ended, why] =
      vtr::testing::panics_with([&full] { (void)full.add(0x100, 4, access::rw); });
  CHECK(ended);
  CHECK(why.contains("no slot is left"));
  space twice;
  REQUIRE(twice.add<ctrl>());
  CHECK(!twice.add<ctrl>()); // offset taken
}

TEST_CASE("regs: a traced bus reports each access in order") {
  space s;
  declare(s);
  struct entry {
    bool write;
    std::uint32_t off;
    unsigned size;
    std::uint64_t v;
  };
  std::vector<entry> log;
  auto sink = [&log](bool w, std::uint32_t off, unsigned size, std::uint64_t v) {
    log.push_back({w, off, size, v});
  };
  block b(traced_bus(s.bus(), sink));
  b.set<ctrl::enable>(true);
  b.set<narrow::all>(9);
  REQUIRE(log.size() == 3u); // read and write of ctrl; one write of narrow
  CHECK(!log[0].write);
  CHECK(log[1].write && log[1].off == ctrl::offset && log[1].v == 1u);
  CHECK(log[2].write && log[2].off == narrow::offset && log[2].size == 2u && log[2].v == 9u);
}

TEST_CASE("regs: the native bus reads and writes memory at base plus offset") {
  alignas(8) std::uint8_t mem[0x28] = {};
  block b(mmio_bus<>(static_cast<volatile void*>(mem)));
  b.write<ctrl>(0x11223344u);
  b.set<wide::top>(0xa);
  std::uint32_t c = 0;
  std::memcpy(&c, mem, 4);
  CHECK_EQ(c, 0x11223344u);
  CHECK_EQ(mem[0x1f], 0xa0);
  CHECK_EQ(b.get<ctrl::count>(), 0x1122u);
}

TEST_CASE("regs: each kind of fault, and none, has a text of its own") {
  CHECK_EQ(vtr::testing::error_text_fault(fault_kind::none, fault_kind::write_read_only), "");
}
