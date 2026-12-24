// A web server knows how long a page is when the page is written, and the header that says so
// goes in front of it.
#include <cstdio>
#include <cstring>
#include <format>
#include <span>
#include <string>
#include <vtr/buffer/lease.hpp>

std::uint32_t size(const std::string& text) { return static_cast<std::uint32_t>(text.size()); }

void put(std::span<std::byte> room, const std::string& text) {
  std::memcpy(room.data(), text.data(), room.size());
}

int main() {
  vtr::static_storage<2048> memory;
  vtr::lease page = memory.borrow();
  page.clear(100); // leaves 100 bytes in front

  for (const char* item : {"tea", "bread", "apples"}) {
    const std::string line = std::format("<li>{}</li>\n", item);
    put(page.append(size(line)), line);
  }
  const std::string header =
      std::format("HTTP/1.1 200 OK\r\nContent-Length: {}\r\n\r\n", page.size());
  put(page.prepend(size(header)), header);

  std::fwrite(page.bytes().data(), 1, page.size(), stdout); // one piece, ready to send
}
