#include <array>
#include <cstddef>
#include <string>
#include <vtr/machine/dma_lines.hpp>
#include <vtr/machine/machine.hpp>
#include <vtr/testing/error_texts.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;

namespace {
// A platform's memory as the domain sees it: virtual is physical; maintenance recorded.
struct log_memory {
  static inline std::string calls;
  static phys_addr phys_of(const void* p) noexcept {
    return phys_addr{reinterpret_cast<std::uintptr_t>(p)};
  }
  static void clean(std::span<const std::byte> s) noexcept {
    calls += "clean:" + std::to_string(s.size()) + " ";
  }
  static void invalidate(std::span<const std::byte> s) noexcept {
    calls += "inval:" + std::to_string(s.size()) + " ";
  }
};
struct coherent_memory : log_memory {
  static constexpr bool coherent = true;
};
struct noncoherent_memory : log_memory {
  static constexpr bool coherent = false;
};

struct no_static_map { // maps leases only: not enough for a driver with rings
  std::expected<dma_addr, machine::dma_error> map(const lease&, machine::dma_direction) noexcept {
    return dma_addr{};
  }
  void unmap(const lease&, machine::dma_direction) noexcept {}
  [[maybe_unused]] static constexpr bool coherent = true;
};
struct untyped_map { // the address as an integer: refused
  std::uint64_t map(const lease&, machine::dma_direction) noexcept { return 0; }
  void unmap(const lease&, machine::dma_direction) noexcept {}
  std::expected<dma_addr, machine::dma_error> map_static(std::span<const std::byte>) noexcept {
    return dma_addr{};
  }
  void unmap_static(std::span<const std::byte>) noexcept {}
  [[maybe_unused]] static constexpr bool coherent = true;
};

struct identity_mmio {
  volatile void* operator()(phys_addr phys, std::uint64_t) const noexcept {
    return reinterpret_cast<volatile void*>(phys.value);
  }
};
struct integer_mmio { // takes an untyped address: a bus address would pass unnoticed
  volatile void* operator()(std::uint64_t phys, std::uint64_t) const noexcept {
    return reinterpret_cast<volatile void*>(phys);
  }
};
struct test_sink {
  unsigned raised = 0;
};
struct other_sink {};
struct lines4 {
  test_sink* sink = nullptr;
  [[nodiscard]] unsigned lines() const noexcept { return 4; }
  [[nodiscard]] machine::msi_message message_for(unsigned line) const noexcept {
    return {dma_addr{0xfee00000}, 48 + line};
  }
  void set_sink(test_sink* s) noexcept { sink = s; }
};
struct lines_without_sink {
  [[nodiscard]] unsigned lines() const noexcept { return 4; }
  [[nodiscard]] machine::msi_message message_for(unsigned) const noexcept { return {}; }
};
struct string_console {
  std::string text;
  void write(std::string_view s) { text += s; }
};

// A driver-shaped user of the concepts: programs `n` lines and writes a summary.
template <machine::interrupt_lines<test_sink> I, machine::console C>
void report_lines(I& lines, test_sink& sink, C& out) {
  lines.set_sink(&sink);
  for (unsigned i = 0; i < lines.lines(); ++i)
    out.write(lines.message_for(i).data == 48 + i ? "ok " : "bad ");
}

// A lease of 64 bytes of `buf` with 16 bytes of data at offset 8: its mapping covers 56.
lease make_lease(std::array<std::byte, 64>& buf) {
  lease l = lease::borrow(buf);
  l.clear(8);
  l.commit(16);
  return l;
}
} // namespace

static_assert(machine::dma_domain<machine::linear_dma_domain<coherent_memory>>);
static_assert(machine::dma_domain<machine::linear_dma_domain<noncoherent_memory>>);
static_assert(!machine::dma_domain<no_static_map>);
static_assert(!machine::dma_domain<untyped_map>);
static_assert(machine::mmio_mapper<identity_mmio>);
static_assert(!machine::mmio_mapper<integer_mmio>);
static_assert(!machine::mmio_mapper<lines4>);
static_assert(machine::interrupt_lines<lines4, test_sink>);
static_assert(!machine::interrupt_lines<lines4, other_sink>);            // wrong sink type
static_assert(!machine::interrupt_lines<lines_without_sink, test_sink>); // no registration
static_assert(machine::console<string_console>);
static_assert(!machine::console<lines4>);

TEST_CASE("machine: a generic user registers its sink and sees every line") {
  string_console c;
  test_sink sink;
  lines4 lines;
  report_lines(lines, sink, c);
  CHECK(lines.sink == &sink);
  CHECK_EQ(c.text, std::string("ok ok ok ok "));
}

TEST_CASE("machine: the identity mapper returns the physical address") {
  identity_mmio m;
  CHECK(m(phys_addr{0x1000}, 16) == reinterpret_cast<volatile void*>(0x1000));
}

TEST_CASE("machine: a lease's mapping covers its data and tailroom") {
  alignas(64) std::array<std::byte, 64> buf{};
  const lease l = make_lease(buf);
  const auto r = machine::dma_range(l);
  CHECK(r.data() == buf.data() + 8);
  CHECK_EQ(r.size(), 56u);
}

TEST_CASE("machine: a read into a lease that holds bytes is mapped both ways") {
  alignas(64) std::array<std::byte, 64> buf{};
  lease held = lease::borrow(buf);
  CHECK(machine::dma_read_direction(held) == machine::dma_direction::from_device);
  held.append(1);
  CHECK(machine::dma_read_direction(held) == machine::dma_direction::both);
}

TEST_CASE("machine: a linear domain translates through its window") {
  alignas(64) std::array<std::byte, 64> buf{};
  const lease l = make_lease(buf);
  const auto phys = log_memory::phys_of(buf.data());
  // The device sees physical memory 0x1000 lower (dma-ranges), all of it.
  machine::linear_dma_domain<coherent_memory> d{{phys_addr{0x1000}, dma_addr{0}, ~0ull - 0x1000}};
  const auto a = d.map(l, machine::dma_direction::to_device);
  REQUIRE(a.has_value());
  CHECK(*a == dma_addr{phys.value + 8 - 0x1000});
  const auto s = d.map_static(std::span<const std::byte>(buf).subspan(32));
  REQUIRE(s.has_value());
  CHECK(*s == dma_addr{phys.value + 32 - 0x1000});
  // The identity by default.
  machine::linear_dma_domain<coherent_memory> id;
  CHECK(id.map(l, machine::dma_direction::both).value() == dma_addr{phys.value + 8});
}

TEST_CASE("machine: memory past the device's window is unaddressable, not truncated") {
  alignas(64) std::array<std::byte, 64> buf{};
  const lease l = make_lease(buf);
  const auto phys = log_memory::phys_of(buf.data());
  // A window ending inside the lease's tailroom (a DMA mask that cuts it): refused.
  machine::linear_dma_domain<coherent_memory> d{{phys_addr{0}, dma_addr{0}, phys.value + 40}};
  CHECK(d.map(l, machine::dma_direction::from_device).error() == machine::dma_error::unaddressable);
  CHECK(d.map_static(std::span<const std::byte>(buf).subspan(0, 40)).has_value());
  CHECK(d.map_static(std::span<const std::byte>(buf).subspan(0, 41)).error() ==
        machine::dma_error::unaddressable);
  // A 32-bit device and memory above 4 GiB.
  machine::linear_dma_domain<coherent_memory> low{{phys_addr{0}, dma_addr{0}, 1ull << 32}};
  if (phys.value + 64 > (1ull << 32))
    CHECK(!low.map(l, machine::dma_direction::to_device).has_value());
}

TEST_CASE("machine: a coherent domain does no cache maintenance") {
  alignas(64) std::array<std::byte, 64> buf{};
  const lease l = make_lease(buf);
  log_memory::calls.clear();
  machine::linear_dma_domain<coherent_memory> d;
  for (auto dir : {machine::dma_direction::to_device, machine::dma_direction::from_device,
                   machine::dma_direction::both}) {
    (void)d.map(l, dir);
    d.unmap(l, dir);
  }
  CHECK_EQ(log_memory::calls, std::string());
}

TEST_CASE("machine: a device's write owns its cache lines when the lease completes the ends") {
  using noncoherent = machine::linear_dma_domain<noncoherent_memory>;
  using coherent = machine::linear_dma_domain<coherent_memory>;
  alignas(64) std::array<std::byte, 256> buf{};
  // Storage [from, to), its data `held` bytes after `headroom`, a write of `bytes` after them.
  const auto owns = [&buf](std::size_t from, std::size_t to, std::uint32_t headroom,
                           std::uint32_t held, std::size_t bytes) {
    lease buffer = lease::borrow(std::span(buf).subspan(from, to - from));
    buffer.clear(headroom);
    buffer.commit(held);
    CHECK(machine::owns_dma_lines<coherent>(buffer, held, bytes));
    return machine::owns_dma_lines<noncoherent>(buffer, held, bytes);
  };
  CHECK(owns(64, 128, 0, 0, 64));  // whole lines
  CHECK(owns(64, 128, 0, 0, 1));   // the tailroom completes the last one
  CHECK(!owns(64, 127, 0, 0, 1));  // and is a byte short
  CHECK(owns(64, 192, 32, 0, 32)); // the headroom completes the first
  CHECK(!owns(65, 192, 31, 0, 32));
  CHECK(owns(64, 192, 8, 24, 32)); // headroom and data together
  CHECK(!owns(65, 192, 7, 24, 32));
  CHECK(owns(65, 192, 7, 56, 64)); // the first line is not written: byte 65 may be shared
  CHECK(!owns(64, 160, 0, 32, 64));
  CHECK(owns(64, 160, 0, 32, 32)); // nor is the last
}

TEST_CASE("machine: a non-coherent domain cleans before a device reads and invalidates "
          "around its writes") {
  alignas(64) std::array<std::byte, 64> buf{};
  const lease l = make_lease(buf);
  machine::linear_dma_domain<noncoherent_memory> d;
  log_memory::calls.clear();
  (void)d.map(l, machine::dma_direction::to_device);
  d.unmap(l, machine::dma_direction::to_device);
  CHECK_EQ(log_memory::calls, std::string("clean:56 "));
  log_memory::calls.clear();
  (void)d.map(l, machine::dma_direction::from_device);
  d.unmap(l, machine::dma_direction::from_device);
  CHECK_EQ(log_memory::calls, std::string("inval:56 inval:56 "));
  log_memory::calls.clear();
  (void)d.map(l, machine::dma_direction::both);
  d.unmap(l, machine::dma_direction::both);
  CHECK_EQ(log_memory::calls, std::string("clean:56 inval:56 inval:56 "));
  // A refused mapping does no maintenance.
  machine::linear_dma_domain<noncoherent_memory> none{{phys_addr{0}, dma_addr{0}, 0}};
  log_memory::calls.clear();
  CHECK(!none.map(l, machine::dma_direction::to_device).has_value());
  CHECK_EQ(log_memory::calls, std::string());
}

TEST_CASE("machine: each reason for no mapping has a text of its own") {
  using machine::dma_error;
  CHECK_EQ(testing::error_text_fault(dma_error::unaddressable, dma_error::shares_a_line), "");
}
