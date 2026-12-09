#include <string>
#include <vtr/machine/machine.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;

namespace {
struct coherent_dma {
  static constexpr bool coherent = true;
  device_address map(const lease& l) noexcept {
    return {reinterpret_cast<std::uint64_t>(l.bytes().data())};
  }
  void unmap(const lease&) noexcept {}
  static std::uint64_t address_of(const void* p) noexcept {
    return reinterpret_cast<std::uint64_t>(p);
  }
};
struct no_address_of { // maps leases only: not enough for a driver with rings
  device_address map(const lease&) noexcept { return {}; }
  void unmap(const lease&) noexcept {}
  [[maybe_unused]] static constexpr bool coherent = true; // present; address_of is not
};
struct no_coherence_trait {
  device_address map(const lease&) noexcept { return {}; }
  void unmap(const lease&) noexcept {}
  static std::uint64_t address_of(const void*) noexcept { return 0; }
};

struct identity_mmio {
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
    return {0xfee00000, 48 + line};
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
} // namespace

static_assert(machine::dma_mapper<coherent_dma>);
static_assert(!machine::dma_mapper<no_address_of>);
static_assert(!machine::dma_mapper<no_coherence_trait>);
static_assert(machine::mmio_mapper<identity_mmio>);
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
  CHECK(m(0x1000, 16) == reinterpret_cast<volatile void*>(0x1000));
}
