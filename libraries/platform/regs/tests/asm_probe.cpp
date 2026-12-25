// Compiled at -O2 by asm_check.py, which reads the instructions of each function.
#include <cstdint>
#include <vtr/regs/regs.hpp>

using namespace vtr::regs;

struct ctrl : reg<0x10, std::uint32_t, access::rw> {
  using enable = field<ctrl, 0, 1>;
  using error = field<ctrl, 8, 1, access::w1c>;
  using fields = field_list<enable, error>;
};
struct status : reg<0x14, std::uint32_t, access::w1c> {
  using rx = field<status, 0, 1>;
};
struct mode : reg<0x18, std::uint32_t, access::rw, w1c<8>> { // the fields as values
  static constexpr bit<0> enable{};
  static constexpr bits<4, 4> speed{};
  static constexpr bit<8> error{};
};
using dev = block<fixed_mmio_bus<0x10000000>>;

// One store of the constant to the fixed address.
extern "C" void probe_write() { dev{}.write<ctrl>(5u); }
// One store of only the field's bit.
extern "C" void probe_clear() { dev{}.clear<status::rx>(); }
// A load, the bit changes (the W1C bit masked, enable set), a store.
extern "C" void probe_set() { dev{}.set<ctrl::enable>(1u); }
// Two fields at once: still one load, one mask, one or, one store.
extern "C" void probe_set_values() { dev{}.set(mode::enable(true), mode::speed(5)); }
// Through a run-time base: the store at the base register plus the offset.
extern "C" void probe_runtime(std::uintptr_t base) { block(mmio_bus<>(base)).write<ctrl>(5u); }
