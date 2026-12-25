// A web server knows how long a page is when the page is written, and the header that says so
// goes in front of it.
#include <cstdio>
#include <format>
#include <vtr/buffer/lease.hpp>

int main() {
  vtr::static_storage<2048> memory;
  vtr::lease page = memory.borrow();
  page.clear(100); // leaves 100 bytes in front

  for (const char* item : {"tea", "bread", "apples"})
    page.append(std::format("<li>{}</li>\n", item));
  page.prepend(std::format("HTTP/1.1 200 OK\r\nContent-Length: {}\r\n\r\n", page.size()));

  std::fwrite(page.bytes().data(), 1, page.size(), stdout); // one piece, ready to send
}
