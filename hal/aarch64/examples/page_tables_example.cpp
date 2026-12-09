// Builds the kind of identity map the AArch64 platform installs (on the host: the tables
// are only built and read back, never used) and prints how each address translates.
#include <cstdint>
#include <cstdio>
#include <vector>
#include <vtr/aarch64/page_tables.hpp>

namespace a64 = vtr::aarch64;

int main() {
  struct alignas(4096) aligned_table {
    a64::table t;
  };
  std::vector<aligned_table> pool(8);
  a64::identity_map m({reinterpret_cast<a64::table*>(pool.data()), pool.size()});
  const std::uint64_t ram = 0x40000000, image = ram + 0x200000;
  m.map(ram, ram + (256u << 20), {});                                // RAM, no-execute
  m.map(image, image + 0x40000, {a64::memory::normal, false, true}); // text
  m.map(0x09000000, 0x09001000, {a64::memory::device, true, false}); // PL011
  for (const std::uint64_t a :
       {std::uint64_t{0}, std::uint64_t{0x09000000}, ram, image, image + 0x40000}) {
    const auto t = m.lookup(a);
    if (!t) {
      std::printf("0x%010llx unmapped\n", static_cast<unsigned long long>(a));
      continue;
    }
    std::printf("0x%010llx level %u, %s%s%s\n", static_cast<unsigned long long>(a), t->level,
                t->attrs.type == a64::memory::device ? "device" : "normal",
                t->attrs.write ? ", writable" : ", read-only",
                t->attrs.execute ? ", executable" : "");
  }
  std::printf("%zu tables\n", m.tables_used());
  return 0;
}
