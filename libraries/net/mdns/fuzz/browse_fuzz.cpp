// Fuzzes mdns::browse_table: messages of strangers, time that passes between them, a program
// that looks rarely, and a memory that refuses. Whatever comes, the table keeps to its
// places, writes messages that can be read, tells of a service's end only after its
// beginning, and never asks to be woken for nothing. address_in (answer.hpp) reads each
// message too.
//
// Input: byte 0: bits 0-2 the places (1 to 8), bit 3 a question has 512 bytes of room, else
// 1,472; bit 4 every fourth block of memory is refused; bit 5 IPv6 addresses and texts are
// followed too. Then messages, each
//   [delay: 1 byte, x100 ms, from 200 on x1 min] [flags: 1 byte] [length: 2 bytes, big-endian]
//   [message]
// flags: bits 0-2 the source; bit 3 the program looks at the news after it; bit 4 the computer
// was away before it.
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <new>
#include <span>
#include <string>
#include <vtr/mdns/answer.hpp>
#include <vtr/mdns/browse.hpp>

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
using table_type = mdns::browse_table<limited_memory>;

// A name without what would steer a display.
bool clean(const char* text) noexcept {
  for (; *text != '\0'; ++text)
    if (static_cast<unsigned char>(*text) < 0x20 || *text == 0x7f)
      return false;
  return true;
}

struct program {
  table_type& table;
  std::map<std::string, int> there; // the services that it was told of

  [[nodiscard]] std::size_t known() const {
    std::size_t count = 0;
    for (const auto& [name, is_there] : there)
      count += is_there != 0 ? 1 : 0;
    return count;
  }

  void look(time::instant now) {
    while (const auto news = table.take_news(now)) {
      require(clean(news->name) && clean(news->host));
      require(std::strlen(news->name) <= news->label_size);
      require(!news->address.is_any() || !news->address6.is_any() || !news->link_local.is_any());
      require(news->link_local.is_any() || news->link_local.is_link_local());
      int& known = there[std::string(news->label())];
      require(known == (news->what == mdns::service_change::came ? 0 : 1));
      known = news->what == mdns::service_change::gone ? 0 : 1;
    }
  }
};

// Sends all that is due; what went must be a question that can be read to its end.
void ask(table_type& table, std::size_t room, time::instant now) {
  const auto out = std::make_unique<std::byte[]>(room);
  for (int i = 0;; ++i) {
    require(i < 64);
    const std::size_t n = table.write_question({out.get(), room}, now);
    if (n == 0)
      return;
    dns::reader r(std::span(out.get(), n));
    const auto h = r.read_header();
    require(h && !h->is_response() && (h->qdcount > 0 || h->ancount > 0));
    dns::reader::question q;
    dns::reader::record known;
    for (unsigned k = 0; k < h->qdcount; ++k)
      require(r.read_question(q));
    for (unsigned k = 0; k < h->ancount; ++k)
      require(r.read_record(known) && known.ttl > 0);
    require(r.offset() == n);
  }
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (size < 1)
    return 0;
  const std::uint8_t mode = data[0];
  std::span<const std::uint8_t> in(data + 1, size - 1);
  const auto most = static_cast<std::uint16_t>((mode & 7) + 1);
  const std::size_t room = (mode & 8) != 0 ? 512 : 1472;
  std::size_t blocks = 0;
  unsigned asked = 0;
  {
    time::instant now = time::instant{} + time::seconds(1000);
    const bool all = (mode & 32) != 0;
    table_type table({.seed = {1, 2}, .type = "_ipp._tcp", .most = most, .ipv6 = all, .texts = all},
                     now, limited_memory{&blocks, (mode & 16) != 0, &asked});
    program someone{table, {}};
    while (in.size() >= 4) {
      const time::instant until =
          now + (in[0] < 200 ? time::milliseconds(100 * in[0]) : time::seconds(60 * (in[0] - 199)));
      const std::uint8_t flags = in[1];
      const std::size_t length =
          std::min<std::size_t>((std::size_t{in[2]} << 8) | in[3], in.size() - 4);
      // What a driver does until then, each time that the table says.
      for (int i = 0; table.next_due(now) <= until; ++i) {
        require(i < 20000);
        const time::instant due = table.next_due(now);
        require(due >= now);
        now = due;
        someone.look(now);
        ask(table, room, now);
        require(table.next_due(now) > now);
      }
      now = until;
      if ((flags & 16) != 0) {
        table.doubt(now, time::seconds(10));
        table.ask_anew(now);
      }
      const auto message = std::make_unique<std::byte[]>(length);
      if (length != 0)
        std::memcpy(message.get(), in.data() + 4, length);
      table.heard({message.get(), length},
                  io::ipv6_address::mapped(io::ipv4_address{0x0a000000u + (flags & 7u)}), now);
      // One that the program knows and that lost its place stays until its end is told.
      require(table.known() <= most + someone.known() && blocks >= table.known());
      // Each service at the most with a sender, a host and its addresses, and a text.
      require(blocks <= table.known() * (3 + table_type::most_addresses + (all ? 1 : 0)));
      table.each(now, [&](const mdns::service_news& s) {
        require(s.port != 0 && s.label_size != 0 && s.label().size() == s.label_size);
      });
      dns::name host;
      require(host.assign("printer.local"));
      const auto answer = mdns::addresses_in({message.get(), length}, host);
      require(!answer.four || (!answer.four->is_any() && !answer.four->is_multicast()));
      require(!answer.six || (!answer.six->is_any() && !answer.six->is_multicast()));
      require(!answer.link_local || answer.link_local->is_link_local());
      if ((flags & 8) != 0)
        someone.look(now);
      in = in.subspan(4 + length);
    }
  }
  require(blocks == 0);
  return 0;
}
