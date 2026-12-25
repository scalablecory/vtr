// Compile-fail tests (regs_refused_*): each case must not compile; case 0, every allowed
// operation, must. The operations a register's access does not allow are absent.
#include <cstdint>
#include <vtr/regs/regs.hpp>

using namespace vtr::regs;

struct ctrl : reg<0x00, std::uint32_t, access::rw> {
  using enable = field<ctrl, 0, 1>;
};
struct status : reg<0x04, std::uint32_t, access::w1c> {
  using rx = field<status, 0, 1>;
};
struct data : reg<0x08, std::uint32_t, access::rc> {
  using low = field<data, 0, 8>;
};
struct command : reg<0x0c, std::uint32_t, access::wo> {};
struct id : reg<0x10, std::uint32_t, access::ro> {
  using rev = field<id, 0, 8>;
};
struct mixed : reg<0x14, std::uint32_t, access::rw> {
  using go = field<mixed, 0, 1>;
  using popped = field<mixed, 8, 8, access::rc>;
  using fields = field_list<go, popped>;
};
struct forgotten : reg<0x18, std::uint32_t, access::rw> { // no `fields`
  using go = field<forgotten, 0, 1>;
  using error = field<forgotten, 8, 1, access::w1c>;
};
struct named : reg<0x1c, std::uint32_t, access::rw, w1c<8>> { // the same, as values
  static constexpr bit<0> go{};
  static constexpr bit<8> error{};
#if VTR_CASE == 11 // a field of plain bits and a flag
  static constexpr bits<7, 2> across{};
#endif
};
struct popping : reg<0x20, std::uint32_t, access::rw, rc<0>> {
  static constexpr bit<4> plain{};
};
#if VTR_CASE == 15 // a bit past the end of the register
struct narrow : reg<0x24, std::uint8_t, access::rw, w1c<8>> {};
#endif

void f(block<mmio_bus<>>& b) {
#if VTR_CASE == 1 // modify of a W1C register: would clear every pending bit
  b.modify<status>([](value<status>&) {});
#elif VTR_CASE == 2  // read of a write-only register
  (void)b.read<command>();
#elif VTR_CASE == 3  // write of a read-only register
  b.write<id>(0u);
#elif VTR_CASE == 4  // a field of a read-to-clear register: the read would consume it
  (void)b.get<data::low>();
#elif VTR_CASE == 5  // set of a read-only field
  b.set<id::rev>(1u);
#elif VTR_CASE == 6  // trigger of a read-write field
  b.trigger<ctrl::enable>();
#elif VTR_CASE == 7  // modify of a register holding a read-to-clear field
  b.modify<mixed>([](value<mixed>&) {});
#elif VTR_CASE == 8  // clear of a field that is not W1C
  b.clear<ctrl::enable>();
#elif VTR_CASE == 9  // get of a plain field beside a read-to-clear one: the read consumes it
  (void)b.get<mixed::go>();
#elif VTR_CASE == 10 // a flag that its register does not list: a set would have cleared it
  b.clear<forgotten::error>();
#elif VTR_CASE == 11
  b.set(named::go, true); // the field's own declaration is refused, whoever uses it
#elif VTR_CASE == 12 // one write cannot change two registers
  b.set(named::go(true), popping::plain(true));
#elif VTR_CASE == 13 // which of the two would it be?
  b.set(named::go(true), named::go(false));
#elif VTR_CASE == 14 // the read that keeps the other bits takes the event
  b.set(popping::plain, true);
#elif VTR_CASE == 15
  (void)b.read(narrow{});
#elif VTR_CASE == 16 // the state of a flag that its register does not list
  (void)b.get<forgotten::error>();
#else                // the control: every allowed operation compiles
  b.set<forgotten::go>(1u);
  b.set(named::go, true);
  b.clear(named::error);
  (void)b.get(named::error);
  (void)b.read(popping{});
  b.modify<ctrl>([](value<ctrl>& v) { v.set<ctrl::enable>(1u); });
  b.set<ctrl::enable>(1u);
  (void)b.read<status>();
  b.clear<status::rx>();
  (void)b.read<data>();
  b.write<command>(1u);
  (void)b.get<id::rev>();
#endif
}

int main() { return 0; }
