// Fuzzes what a net::service_browser knows (detail/service_book.hpp): messages of strangers on
// three links, over IPv4 and IPv6, about two types; links that come, go and change; time that
// passes; a program that looks rarely; and a memory that refuses. Whatever comes, a service is
// found before it changes or goes, the program's list is the browser's, every service has an
// address, a port and texts that steer no display, and nothing asks to be woken for nothing.
//
// Input: byte 0: bits 0-2 the most services (1 to 8), bit 3 a question has 512 bytes of room, else
// 1,472; bit 4 every fourth block of memory is refused. Then messages, each
//   [delay: 1 byte, x100 ms, from 200 on x1 min] [flags: 1 byte] [length: 2 bytes, big-endian]
//   [message]
// flags: bits 0-1 the link (3 is the first again); bit 2 it comes over IPv6; bit 3 the program
// looks at the news after it; bit 4 the computer slept before it; bit 5 the link goes before it,
// and comes back with the next message that has this bit; bits 6 and 7 the link has another address
// or returned.
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <new>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/core/failure.hpp>
#include <vtr/dns/message.hpp>
#include <vtr/neighbors/detail/service_book.hpp>

using namespace vtr;

namespace {

void require(bool holds) noexcept {
  if (!holds)
    std::abort();
}

struct limited_memory {
  std::size_t* out;
  bool refuses;
  unsigned* asked;
  void* allocate(std::size_t n, std::size_t align) noexcept {
    if (refuses && ++*asked % 4 == 0)
      return nullptr;
    ++*out;
    return ::operator new(n, std::align_val_t{align < 16 ? 16 : align}, std::nothrow);
  }
  void deallocate(void* p, std::size_t, std::size_t align) noexcept {
    --*out;
    ::operator delete(p, std::align_val_t{align < 16 ? 16 : align});
  }
};
using book_type = net::detail::service_book<limited_memory>;

// Text without what would steer a display.
bool clean(std::string_view text) noexcept {
  return std::ranges::none_of(
      text, [](char c) { return static_cast<unsigned char>(c) < 0x20 || c == 0x7f; });
}

void check(const net::service& one) {
  require(clean(one.name) && clean(one.host) && one.name[0] != '\0');
  require(one.type == std::string_view("_ipp._tcp") || one.type == std::string_view("_ipps._tcp"));
  const io::ipv6_address at = one.address.address();
  require(at != io::ipv6_address{} && !at.is_multicast());
  // Only a link-local address needs its link, and then it has one.
  const unsigned link = one.address.link();
  require(one.address.port() != 0 && link <= 3 && (link != 0) == at.is_link_local());
  one.text.each(
      [](const mdns::text_entry& entry) { require(clean(entry.key) && clean(entry.value)); });
  (void)one.text.raw("ty");
  const auto page = one.url("/status");
  require(clean(page) && std::string_view(page).ends_with("/status"));
  require(std::string_view(page).starts_with(one.type[4] == 's' ? "https://" : "http://"));
}

// Looks when it was woken, or at the time that the book gave when it looked last.
struct program {
  book_type& book;
  std::size_t there = 0; // found and not gone
  time::instant wakes{};

  void work(time::instant now) {
    for (int pieces = 0; !book.work(now, 2); ++pieces)
      require(pieces < 100000);
  }
  void look(time::instant now, bool all) {
    work(now);
    while (const auto news = book.take_news(all)) {
      check(*news);
      there += news->what == net::service_change::found ? 1u : 0u;
      require(there > 0);
      there -= news->what == net::service_change::gone ? 1u : 0u;
    }
    wakes = book.next_news(now);
    require(wakes > now); // else who waits for news spins
  }
};

// Sends all that is due there; what went must be a question that can be read to its end. True when
// one went: the program is to look.
bool ask(book_type& book, std::size_t at, std::size_t room, time::instant now) {
  const auto out = std::make_unique<std::byte[]>(room);
  bool one_went = false;
  for (int i = 0;; ++i) {
    require(i < 1000);
    const auto question = book.write_question(at, {out.get(), room}, now);
    if (question.size == 0)
      break;
    one_went = true;
    dns::reader r(std::span(out.get(), question.size));
    const auto h = r.read_header();
    require(h && !h->is_response() && (h->qdcount > 0 || h->ancount > 0));
    dns::reader::question q;
    dns::reader::record known;
    for (unsigned k = 0; k < h->qdcount; ++k)
      require(r.read_question(q));
    for (unsigned k = 0; k < h->ancount; ++k)
      require(r.read_record(known) && known.ttl > 0);
    require(r.offset() == question.size);
  }
  require(book.next_question(at, now) > now); // else who sends spins
  return one_went;
}

struct place {
  net::link_info link;
  std::optional<std::size_t> at; // while the link is there
};

net::link_info link_number(std::uint32_t n) {
  net::link_info link{.number = n,
                      .ipv4 = io::ipv4_address::from_octets(10, 0, static_cast<std::uint8_t>(n), 1),
                      .ipv4_prefix = 24};
  if (n != 2) { // the second has IPv4 alone
    link.ipv6[0] = io::ipv6_address::from_groups(0xfe80, 0, 0, 0, 0, 0, 0, 1);
    link.ipv6_prefix[0] = 64;
    link.ipv6_count = 1;
  }
  return link;
}

// A driver's work: false when there was no memory.
bool match(book_type& book, place& on, time::instant now) {
  try {
    if (!on.at)
      on.at = book.open(on.link, now);
    else
      book.update(*on.at, on.link, now);
  } catch (const vtr::out_of_space&) {
    return false;
  }
  return true;
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (size < 1)
    return 0;
  const std::uint8_t mode = data[0];
  std::span<const std::uint8_t> in(data + 1, size - 1);
  const auto most = static_cast<std::uint32_t>((mode & 7) + 1);
  const std::size_t room = (mode & 8) != 0 ? 512 : 1472;
  std::size_t blocks = 0;
  unsigned asked = 0;
  {
    time::instant now = time::instant{} + time::seconds(1000);
    book_type book(net::service_kind{{"_ipp._tcp", "_ipps._tcp"}}, most, {1, 2},
                   limited_memory{&blocks, (mode & 16) != 0, &asked});
    std::array<place, 3> places{{{link_number(1), {}}, {link_number(2), {}}, {link_number(3), {}}}};
    for (place& on : places)
      (void)match(book, on, now);
    program someone{book};
    int wakes = 0;
    while (in.size() >= 4 && wakes < 20000) {
      const time::instant until =
          now + (in[0] < 200 ? time::milliseconds(100 * in[0]) : time::seconds(60 * (in[0] - 199)));
      const std::uint8_t flags = in[1];
      const std::size_t length =
          std::min<std::size_t>((std::size_t{in[2]} << 8) | in[3], in.size() - 4);
      while (true) { // what a driver does until then, each time that the book says
        time::instant due = someone.wakes;
        for (const place& on : places)
          if (on.at)
            due = std::min(due, book.next_question(*on.at, now));
        if (due > until || ++wakes >= 20000)
          break;
        now = std::max(now, due);
        bool woken = someone.wakes <= now;
        for (const place& on : places)
          if (on.at)
            woken = ask(book, *on.at, room, now) || woken;
        // Nobody else wakes the program: it must not sleep past anything.
        require(woken || book.next_news(now) >= someone.wakes);
        if (woken)
          someone.look(now, false);
      }
      now = until;
      if ((flags & 16) != 0)
        book.slept(now);
      place& on = places[(flags & 3) % 3];
      if ((flags & 64) != 0)
        on.link.ipv4 = io::ipv4_address{on.link.ipv4.value ^ 2};
      if ((flags & 128) != 0)
        ++on.link.returns;
      if ((flags & 32) != 0 && on.at) {
        book.close(*on.at, now);
        on.at.reset();
      } else if ((flags & (32 | 64 | 128)) != 0) {
        (void)match(book, on, now);
      }
      const auto message = std::make_unique<std::byte[]>(length);
      if (length != 0)
        std::memcpy(message.get(), in.data() + 4, length);
      const io::ipv6_address from =
          (flags & 4) != 0 ? io::ipv6_address::from_groups(0xfe80, 0, 0, 0, 0, 0, 0, 7)
                           : io::ipv6_address::mapped(io::ipv4_address{on.link.ipv4.value + 10});
      if (on.at)
        book.heard(*on.at, {message.get(), length}, from, now);
      someone.wakes = now;
      if ((flags & 8) != 0) {
        someone.look(now, true);
        std::size_t known = 0;
        book.each([&](const net::service& one) {
          check(one);
          ++known;
        });
        require(known == someone.there && known <= most);
      }
      // A link has a block and two conversations; in each are the services of both types, each at
      // the most with a text, a sender, a host and its 16 addresses, and a group. And there is the
      // list of them all, with those of which the program is still to be told that they went.
      const std::size_t in_one = 2 * std::size_t{most};
      require(blocks <= 3 * (1 + 2 * (1 + in_one * (4 + 16 + 1))) + 2 * (2 * std::size_t{most}));
      in = in.subspan(4 + length);
    }
  }
  require(blocks == 0);
  return 0;
}
