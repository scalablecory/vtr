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

void f(block<mmio_bus<>>& b) {
#if VTR_CASE == 1 // modify of a W1C register: would clear every pending bit
  b.modify<status>([](value<status>&) {});
#elif VTR_CASE == 2 // read of a write-only register
  (void)b.read<command>();
#elif VTR_CASE == 3 // write of a read-only register
  b.write<id>(0u);
#elif VTR_CASE == 4 // a field of a read-to-clear register: the read would consume it
  (void)b.get<data::low>();
#elif VTR_CASE == 5 // set of a read-only field
  b.set<id::rev>(1u);
#elif VTR_CASE == 6 // trigger of a read-write field
  b.trigger<ctrl::enable>();
#elif VTR_CASE == 7 // modify of a register holding a read-to-clear field
  b.modify<mixed>([](value<mixed>&) {});
#elif VTR_CASE == 8 // clear of a field that is not W1C
  b.clear<ctrl::enable>();
#elif VTR_CASE == 9 // get of a plain field beside a read-to-clear one: the read consumes it
  (void)b.get<mixed::go>();
#else               // the control: every allowed operation compiles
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
