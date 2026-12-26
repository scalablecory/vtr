// A museum's guest book. In the morning somebody puts a card in, and nobody asks of which kind it
// is: the cards of two days are here, pieces of memory.
#include <cstddef>
#include <cstdio>
#include <string_view>
#include <vector>
#include <vtr/any_drive/any_drive.hpp>
#include <vtr/block/memory_device.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/exec/run.hpp>

using card_type = vtr::block::memory_device<>;

constexpr const char* book = "/guest-book.txt"; // a name that no other program gives a file

vtr::task<void> sign(card_type& card, std::string_view guest) {
  vtr::any_drive drive(card, {.ours = book});
  try {
    co_await drive.append(book, guest); // a line at the end

    const auto files = co_await drive.list("/");
    for (const auto& file : files)
      std::printf("%.*s: %u bytes\n", static_cast<int>(file.name.size()), file.name.data(),
                  static_cast<unsigned>(file.size));
  } catch (const vtr::failure& e) {
    std::printf("not written: %s\n", e.what());
  }
}

int main() {
  std::vector<std::byte> first(1 << 20), second(1 << 20), third(1 << 20);
  card_type monday({.volatile_cache = false}, first, {}, {});
  card_type tuesday({.volatile_cache = false}, second, {}, {});
  card_type wednesday({.volatile_cache = false}, third, {}, {}); // nobody has formatted it

  vtr::fat::drive small(monday);
  vtr::exfat::drive large(tuesday);
  vtr::exec::run(small.erase_and_format(), monday); // as the cards come from the shop
  vtr::exec::run(large.erase_and_format(), tuesday);

  vtr::exec::run(sign(monday, "Ada: we liked the clocks\n"), monday);
  vtr::exec::run(sign(tuesday, "Tom: more dinosaurs please\n"), tuesday);
  vtr::exec::run(sign(wednesday, "Eve: lovely\n"), wednesday);
}
