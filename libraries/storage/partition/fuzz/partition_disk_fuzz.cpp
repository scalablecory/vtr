// make_table() and repair() on disks that were bent byte by byte: disk_check.hpp has the input's
// form and what is asked of them.
#include "disk_check.hpp"

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (disk_check::wrong_with({data, size}) != nullptr)
    __builtin_trap();
  return 0;
}
