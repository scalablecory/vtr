// Which software answers at a mail server? It says so itself, in the first line (IMAP over TLS).
#include <cstdio>
#include <print>
#include <string>
#include <vtr/buffer/line_reader.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/net/system_network.hpp>
#include <vtr/tls/connect.hpp>

using namespace vtr;
using namespace vtr::literals;

task<void> say_hello(auto& net, std::string_view server) {
  auto mail = co_await tls::connect(net, server, 993, {.within = 10_s});

  std::string bye = "a1 LOGOUT\r\n";
  std::byte room[2048], cut[2048];
  line_reader lines(lease::borrow(cut));
  while (true) {
    const auto got = co_await mail.read(lease::borrow(room));
    if (*got.status == 0)
      break; // it said goodbye
    auto rest = got.buffer.bytes();
    while (const auto line = lines.next(rest)) {
      std::println("{}", *line);
      if (line->starts_with("* OK")) {
        auto out = lease::borrow(std::as_writable_bytes(std::span(bye)));
        out.set_region(0, static_cast<std::uint32_t>(bye.size()));
        co_await io::write_all(mail, std::move(out), {}, io::write_option::flush);
      }
    }
    if (lines.too_long())
      break;
  }
  co_await mail.finish();
}

int main(int argc, char** argv) try {
  if (argc != 2)
    return std::puts("usage: mail_hello SERVER"), 1;
  net::run([&](auto& net) { return say_hello(net, argv[1]); });
} catch (const failure& e) { // no such name, nobody answers, or it is somebody else
  std::println("{}: {}", argv[1], e.what());
  return 1;
}
