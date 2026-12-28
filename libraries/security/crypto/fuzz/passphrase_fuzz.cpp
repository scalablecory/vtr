// Fuzzes a file locked with a passphrase, as somebody else may have made it. The input is such a
// file: it must not open, must be refused for the reason that its first bytes give, and must not
// take more memory or work than the caller allows. The same input is also locked as content, and
// has to come back, and then changed in one place that the input chooses, and must not.
#include <algorithm>
#include <cstdint>
#include <span>
#include <vector>
#include <vtr/crypto/passphrase_box.hpp>

namespace {

using namespace vtr::crypto;

// 32 KiB of memory and 96 of work: a minute tries many thousand files.
constexpr argon2_cost most{.memory_kib = 32, .passes = 2};
constexpr weak_cost least{{.memory_kib = 8, .passes = 1}};

// Counts, and does not say so: make() refuses a source that is known to repeat itself.
struct counter {
  std::uint8_t next = 0;
  bool fill(std::span<std::byte> to) noexcept {
    for (std::byte& b : to)
      b = std::byte{next++};
    return true;
  }
};

void require(bool right) {
  if (!right)
    __builtin_trap();
}

void open_as_file(std::span<const std::byte> file) {
  counter chance;
  const auto opened = passphrase_box::open("words", "name", file, chance, most);
  require(!opened);
  const auto [why, asked] = opened.error();
  const bool begins = file.size() >= 8 && as_text(file.first(8)) == "vtrlock1";
  require(begins == (why != passphrase_refusal::not_locked_so));
  if (why == passphrase_refusal::too_costly) {
    require(asked.memory_kib == load_le32(&file[8]) && asked.passes == load_le32(&file[12]));
    require(asked.valid() &&
            (asked.memory_kib > most.memory_kib || asked.work_kib() > most.work_kib()));
  }
  require(why != passphrase_refusal::damaged); // nobody found the words' check

  // The same in memory of exactly the size that is allowed, where a read or a write behind it is
  // seen, and in a room that must stay as it is.
  std::vector<argon2_block> memory(most.blocks());
  const std::size_t more = passphrase_box::overhead;
  std::vector<std::byte> room(file.size() < more ? 0 : file.size() - more, std::byte{0xa5});
  const auto again =
      passphrase_box::open(room, "words", "name", file, chance, memory, most.work_kib());
  require(!again && again.error().why == why);
  require(std::ranges::all_of(room, [](std::byte b) { return b == std::byte{0xa5}; }));
}

void lock_and_change(std::span<const std::byte> in) {
  counter chance;
  auto file = passphrase_box::make("words", least, chance).lock({.name = "name", .content = in});
  const auto back = passphrase_box::open("words", "name", file, chance, most);
  require(back && std::ranges::equal(back->content, in));
  if (in.size() < 3)
    return;
  const auto at = (std::to_integer<std::size_t>(in[0]) << 8 | std::to_integer<std::size_t>(in[1]));
  if (in[2] == std::byte{})
    return;
  const std::size_t place = at % file.size();
  file[place] ^= in[2];
  const auto changed = passphrase_box::open("words", "name", file, chance, most);
  require(!changed);
  // Behind the header the words are still right, and in it they never are.
  require((changed.error().why == passphrase_refusal::damaged) == (place >= 68));
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (size > 1024)
    return 0;
  const auto in = std::as_bytes(std::span(data, size));
  open_as_file(in);
  lock_and_change(in);
  return 0;
}
