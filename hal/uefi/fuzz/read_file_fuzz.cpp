// A medium that lies (tests/fake_medium.hpp). The input is text: up to 8 numbers, then a new line,
// then the path that is asked for. The numbers: the size that the file is said to have, its true
// size, the most that one read gives, how much more a read says that it gave, how many reads go
// well, the size of the file's record, how long the caller's array is, and which step fails (1 the
// volume, 2 the opening, 3 the record, 4 the memory).
// Whatever comes: nothing stays open; what is given is the whole file, as long as it was said to
// be; and after an error no memory is left behind.
#include "../tests/fake_medium.hpp"

#include <cstdint>
#include <cstdlib>
#include <memory>
#include <string>
#include <vtr/uefi/read_file.hpp>

namespace {

void check(bool holds) {
  if (!holds)
    std::abort();
}

void check_file(const fake::medium& medium,
                const std::expected<vtr::uefi::file_contents, vtr::uefi::file_error>& got) {
  check(medium.opened == medium.closed);
  if (!got)
    return;
  for (const auto& [path, file] : medium.files)
    if (!file.directory && file.told == got->bytes.size() &&
        std::ranges::equal(file.bytes, got->bytes))
      return;
  check(false);
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  std::uint64_t v[8] = {};
  std::size_t n = 0, at = 0;
  for (bool in_number = false; at < size && data[at] != '\n'; ++at) {
    const bool digit = data[at] >= '0' && data[at] <= '9';
    if (!digit && in_number && n < 7)
      ++n;
    if (digit)
      v[n] = v[n] * 10 + (data[at] - '0');
    in_number = digit;
  }
  std::u16string path;
  for (++at; at < size && path.size() < 1000; ++at)
    path += static_cast<char16_t>(data[at]);

  fake::medium medium;
  medium.add_directory(u"d");
  medium.add(u"d/f", std::string(v[1] % 5000, 'x'));
  medium.files[u"d/f"].told = v[0];
  medium.read_most = v[2] % 5000 + 1;
  medium.boast = v[3];
  medium.reads_before_failure = static_cast<int>(v[4] % 5000) - 1;
  medium.info_bytes = v[5];
  medium.volume = v[7] == 1 ? fake::device_error : vtr::uefi::success;
  medium.open = v[7] == 2 ? fake::device_error : vtr::uefi::success;
  medium.info = v[7] == 3 ? fake::device_error : vtr::uefi::success;
  medium.pool_empty = v[7] == 4;
  medium.pool_most = 20'000; // or a size that is a lie takes most of the time

  const std::unique_ptr<std::byte[]> exact(new std::byte[v[6] % 5000]);
  check_file(medium,
             vtr::uefi::read_file(medium.table, medium.image(), path, {exact.get(), v[6] % 5000}));
  check(medium.pool.empty());
  const auto got = vtr::uefi::read_file(medium.table, medium.image(), path);
  check_file(medium, got);
  check(medium.pool.size() == (got && !got->bytes.empty() ? 1 : 0));
  return 0;
}
