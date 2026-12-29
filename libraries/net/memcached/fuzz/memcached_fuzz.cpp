// Fuzzes what a server can send. The input's first byte is the most that a value may have, the
// rest is what comes. Each answer is read from a heap block of its own size, once with all that
// follows and once cut at half of it, and has to be what the slow and plain reader of the tests
// makes of the same bytes.
#include "../tests/plain_reader.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vtr/memcached/wire.hpp>

using namespace vtr;
using memcached::answer;

namespace {

void check(bool good) {
  if (!good)
    __builtin_trap();
}

answer read(std::span<const std::byte> bytes, std::size_t most) {
  const std::unique_ptr<std::byte[]> own(new std::byte[bytes.size()]);
  std::ranges::copy(bytes, own.get());
  answer got = memcached::read_answer({own.get(), bytes.size()}, most);
  const plain::reading want =
      plain::read({reinterpret_cast<const char*>(bytes.data()), bytes.size()}, most);
  check(got.what == want.what && got.size == want.size && got.number == want.number);
  check(got.key == want.key && got.token == want.token);
  check(std::ranges::equal(got.value, std::as_bytes(std::span(want.value))));
  return got;
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (size == 0)
    return 0;
  const std::size_t most = data[0];
  std::span<const std::byte> rest(reinterpret_cast<const std::byte*>(data + 1), size - 1);
  for (int answers = 0; answers < 64; ++answers) {
    const answer got = read(rest, most);
    (void)read(rest.first(rest.size() / 2), most);
    if (got.what == answer::kind::more || got.what == answer::kind::broken ||
        got.size > rest.size())
      break;
    check(got.size != 0);
    rest = rest.subspan(static_cast<std::size_t>(got.size));
  }
  return 0;
}
