// Fuzzes distrust_list::parse with what stands in a registry. A list that is taken names only
// hashes of known lengths, and without its last byte it is not taken. A refusal has a name.
#include <cstdint>
#include <span>
#include <vtr/x509/distrust_list.hpp>

namespace {

using namespace vtr::x509;

void require(bool holds) {
  if (!holds)
    __builtin_trap();
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  const auto in = std::as_bytes(std::span(data, size));
  const auto list = distrust_list::parse(in);
  if (!list) {
    require(to_string(list.error()) != "?");
    return 0;
  }
  require(!distrust_list::parse(in.first(size - 1)));
  // What looks like an entry, found without the parser: if it is named, its length is known.
  for (std::size_t i = 0; i + 4 <= size; ++i) {
    const std::size_t length = data[i + 3];
    if (data[i] != 0x30 || data[i + 2] != 0x04 || i + 4 + length > size)
      continue;
    if (list->names(in.subspan(i + 4, length)))
      require(length == 16 || length == 20 || length == 32 || length == 48 || length == 64);
  }
  require(!list->names({}));
  return 0;
}
