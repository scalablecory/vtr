// Target of decision 0256: what this library's guide should be able to show. Not built yet.
//
// A page with its header in front, a camera's pictures, a chat message for everybody, and
// lines from strangers.
#include <cstdio>
#include <format>
#include <string_view>
#include <vector>
#include <vtr/buffer/lease.hpp>
#include <vtr/buffer/line_reader.hpp>
#include <vtr/buffer/shared.hpp>

void send_page() {
  vtr::static_storage<2048> memory;
  vtr::lease page = memory.borrow();
  page.clear(100); // leaves 100 bytes in front
  for (const char* item : {"tea", "bread", "apples"})
    page.append(std::format("<li>{}</li>\n", item));
  page.prepend(std::format("HTTP/1.1 200 OK\r\nContent-Length: {}\r\n\r\n", page.size()));
  std::fwrite(page.bytes().data(), 1, page.size(), stdout); // one piece, ready to send
}

class camera {
public:
  // The next picture, or an empty lease while all three are in use.
  vtr::lease take() {
    for (slot& s : slots_)
      if (!s.in_use) {
        s.in_use = true;
        return vtr::lease::lend(s.pixels, s); // calls s.give_back() when it is let go
      }
    return {};
  }

private:
  struct slot {
    bool in_use = false;
    alignas(64) std::byte pixels[320 * 240];
    void give_back() noexcept { in_use = false; }
  };
  slot slots_[3];
};

camera door;
vtr::static_storage<64> longest_line; // nobody may send a longer one

int main() {
  send_page();

  std::vector<vtr::lease> to_save;
  while (vtr::lease picture = door.take())
    to_save.push_back(std::move(picture));
  std::printf("%zu pictures wait\n", to_save.size());

  // One copy of the message, for all who read it.
  vtr::static_storage<1024> memory;
  vtr::lease message = memory.borrow();
  message.append("anna: lunch at 12");
  const auto line = vtr::share(std::move(message));
  const std::vector room(3, line);
  std::printf("%u hold it\n", line.use_count());

  // The same lines, however the network cuts them.
  vtr::line_reader lines(longest_line.borrow());
  for (const std::string_view packet : {"HELO an", "na\r\nLUN", "CH 12\r\nBY"}) {
    auto rest = std::as_bytes(std::span(packet));
    while (const auto said = lines.next(rest))
      std::printf("[%.*s]\n", static_cast<int>(said->size()), said->data());
    if (lines.too_long())
      return 1; // somebody sends a line without an end
  }
}
