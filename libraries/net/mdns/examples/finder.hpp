// For your program to take: finds machines and services by their names on the local network,
// over IPv4. It asks and listens for a few seconds; it keeps nothing and watches nothing.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>
#include <vtr/dns/message.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/mdns/responder.hpp>
#include <vtr/net/stack.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>

// guide: finder
struct found_service {
  std::string name; // for people: "Coffee machine"
  std::string host; // "coffee.local"
  vtr::io::ipv4_address address;
  std::uint16_t port = 0;
};

class finder {
public:
  // Anyone can answer, as often as they like: more services than this are left out. One that
  // nobody gives an address for makes room for the next.
  static constexpr std::size_t most = 32;

  finder(vtr::net::stack& machine, vtr::exec::executor& loop) : machine_(&machine), loop_(&loop) {}

  // The address of "coffee.local", from whoever answers first. Nothing after three seconds.
  vtr::task<std::optional<vtr::io::ipv4_address>> find_host(const char* host,
                                                            vtr::io::cancel_token stop) {
    vtr::dns::name wanted;
    if (!wanted.assign(host))
      co_return std::nullopt;
    auto socket = machine_->udp_bind(0); // any port: whoever hears it answers to this one
    for (int attempt = 0; attempt < 3 && !stop.requested(); ++attempt) {
      co_await ask(socket, wanted, vtr::dns::type_a);
      const vtr::time::instant end = loop_->now() + vtr::time::seconds(1);
      while (true) {
        const vtr::lease answer = co_await next_answer(socket, end, stop);
        if (answer.empty())
          break;
        std::optional<vtr::io::ipv4_address> address;
        each_record(answer, vtr::dns::type_a, [&](const record& r) {
          if (equal(r.rname, wanted))
            address = address_in(r);
        });
        if (address)
          co_return address;
      }
    }
    co_return std::nullopt;
  }

  // Who offers "_http._tcp"? Takes three seconds, because nobody can say that all have
  // answered, and up to ten while there is news. A machine does not find its own services.
  vtr::task<std::vector<found_service>> find_services(const char* type,
                                                      vtr::io::cancel_token stop) {
    std::vector<found_service> complete;
    vtr::dns::name wanted;
    if (!wanted.assign((std::string(type) + ".local").c_str()))
      co_return complete;
    std::vector<entry> found;
    auto socket = machine_->udp_bind(0);
    bool news = true;
    for (int round = 0; (round < 3 || (news && round < 10)) && !stop.requested(); ++round) {
      const std::size_t before = found.size();
      if (std::ranges::count_if(found, has_address) < static_cast<std::ptrdiff_t>(most))
        co_await ask(socket, wanted, vtr::dns::type_ptr, found);
      int asked = 0; // most answers have told it all; ask for what is missing, a few at a time
      for (entry& e : found)
        if (!has_address(e) && e.attempts < 3 && asked < 6) {
          ++e.attempts;
          ++asked;
          co_await ask(socket, e.port == 0 ? e.instance : e.host,
                       e.port == 0 ? vtr::dns::type_srv : vtr::dns::type_a);
        }
      const vtr::time::instant end = loop_->now() + vtr::time::seconds(1);
      while (true) {
        const vtr::lease answer = co_await next_answer(socket, end, stop);
        if (answer.empty())
          break;
        take(answer, wanted, found);
      }
      news = asked != 0 || found.size() != before;
    }
    for (const entry& e : found)
      if (has_address(e))
        complete.push_back({text(e.instance, wanted.size), text(e.host, 1), e.address, e.port});
    co_return complete;
  }
  // guide: end

private:
  using record = vtr::dns::reader::record;
  struct entry {
    vtr::dns::name instance{}, host{};
    vtr::io::ipv4_address address{};
    std::uint16_t port = 0;
    int attempts = 0; // questions for what its first answer left out
  };
  static bool has_address(const entry& e) { return !e.address.is_any(); }

  // `known`: who has answered already and need not do so again, as far as they fit in one
  // packet. This makes room for the others: a socket holds only a few answers at once.
  vtr::task<void> ask(vtr::net::udp_socket& socket, const vtr::dns::name& name, std::uint16_t type,
                      std::span<const entry> known = {}) {
    std::size_t size = 100 + name.size, fit = 0;
    while (fit < known.size() && size + name.size + known[fit].instance.size + 10 <= 1400)
      size += name.size + known[fit++].instance.size + 10;
    vtr::lease question = buffers_.try_acquire();
    if (question.empty())
      co_return; // the next round asks again
    vtr::dns::writer w(question.spare());
    w.write_header({.qdcount = 1, .ancount = static_cast<std::uint16_t>(fit)});
    w.write_question(name, type, vtr::dns::class_in);
    for (const entry& e : known.first(fit))
      w.write_record(name, vtr::dns::type_ptr, vtr::dns::class_in, vtr::mdns::service_ttl,
                     std::as_bytes(std::span(e.instance.bytes, e.instance.size)));
    question.commit(static_cast<std::uint32_t>(w.size()));
    (void)co_await socket.send_to(std::move(question), {vtr::mdns::group, vtr::mdns::port});
  }

  // The next answer from a machine on this network, or an empty lease at `end` or `stop`.
  vtr::task<vtr::lease> next_answer(vtr::net::udp_socket& socket, vtr::time::instant end,
                                    vtr::io::cancel_token stop) {
    while (loop_->now() < end && !stop.requested()) {
      vtr::io::linked_cancel_source late(stop);
      vtr::exec::executor::deadline timer(*loop_, late.source(), end);
      auto got = co_await socket.receive_from(buffers_.try_acquire(), late.token());
      if (!got.status)
        break;
      const auto header = vtr::dns::reader(got.buffer.bytes()).read_header();
      if (header && header->is_response() && got.status->source.port() == vtr::mdns::port &&
          machine_->interface().on_link(got.status->source.address()))
        co_return std::move(got.buffer);
    }
    co_return vtr::lease{};
  }

  // Calls `use` with each record of this type. A broken message ends at its first bad record.
  template <class Use>
  static void each_record(const vtr::lease& message, std::uint16_t type, Use&& use) {
    vtr::dns::reader r(message.bytes());
    const auto header = r.read_header();
    vtr::dns::reader::question asked;
    for (unsigned i = 0; header && i < header->qdcount; ++i)
      if (!r.read_question(asked))
        return;
    const unsigned records = header ? header->ancount + header->nscount + header->arcount : 0u;
    record next;
    for (unsigned i = 0; i < records && r.read_record(next); ++i)
      if (next.type == type && (next.rclass & 0x7fff) == vtr::dns::class_in && next.ttl != 0)
        use(next);
  }

  // Services, then where they are, then the addresses: a message may have them in any order.
  static void take(const vtr::lease& message, const vtr::dns::name& type,
                   std::vector<entry>& found) {
    const auto name_at = [&](const record& r, std::size_t skip, vtr::dns::name& out) {
      vtr::dns::reader inside(message.bytes()); // a name may point back into the message
      inside.seek(static_cast<std::size_t>(r.rdata.data() - message.bytes().data()) + skip);
      return r.rdata.size() > skip && inside.read_name(out);
    };
    each_record(message, vtr::dns::type_ptr, [&](const record& r) {
      vtr::dns::name instance;
      if (!equal(r.rname, type) || !name_at(r, 0, instance) || instance.size <= type.size)
        return;
      for (const entry& e : found)
        if (equal(e.instance, instance))
          return;
      if (found.size() == most) { // whoever has no address yet gives way, the oldest first
        const auto weak = std::ranges::find_if_not(found, has_address);
        if (weak == found.end())
          return;
        found.erase(weak);
      }
      found.push_back({.instance = instance});
    });
    each_record(message, vtr::dns::type_srv, [&](const record& r) {
      for (entry& e : found)
        if (equal(e.instance, r.rname) && name_at(r, 6, e.host))
          e.port = vtr::load_be16(r.rdata.data() + 4);
    });
    each_record(message, vtr::dns::type_a, [&](const record& r) {
      for (entry& e : found)
        if (e.port != 0 && equal(e.host, r.rname))
          e.address = address_in(r).value_or(e.address);
    });
  }

  static std::optional<vtr::io::ipv4_address> address_in(const record& r) {
    if (r.rdata.size() != 4)
      return std::nullopt;
    return vtr::io::ipv4_address{vtr::load_be32(r.rdata.data())};
  }

  // The name without its last `tail` bytes, for people. It comes from a stranger: what could
  // steer a display becomes a question mark.
  static std::string text(const vtr::dns::name& name, std::size_t tail) {
    std::string out;
    for (std::size_t at = 0; at + tail < name.size; at += 1u + name.bytes[at]) {
      if (at != 0)
        out += '.';
      const std::span label(name.bytes + at + 1, name.bytes[at]);
      for (std::size_t i = 0; i < label.size();) {
        const std::size_t size = harmless(label.subspan(i));
        if (size == 0)
          out += '?';
        else
          out.append(reinterpret_cast<const char*>(&label[i]), size);
        i += size == 0 ? 1 : size;
      }
    }
    return out;
  }

  // The bytes of the first letter in `utf8`, or 0 for one not to show: broken UTF-8, the
  // control characters, and those that turn the direction of the text or cannot be seen.
  static std::size_t harmless(std::span<const std::uint8_t> utf8) {
    const std::uint8_t lead = utf8[0];
    const std::size_t size = lead < 0x80   ? 1
                             : lead < 0xc2 ? 0
                             : lead < 0xe0 ? 2
                             : lead < 0xf0 ? 3
                             : lead < 0xf5 ? 4
                                           : 0;
    if (size == 0 || size > utf8.size())
      return 0;
    std::uint32_t letter = size == 1 ? lead : lead & (0x7fu >> size);
    for (std::size_t i = 1; i < size; ++i) {
      if ((utf8[i] & 0xc0) != 0x80)
        return 0;
      letter = letter << 6 | (utf8[i] & 0x3fu);
    }
    const auto within = [letter](std::uint32_t first, std::uint32_t last) {
      return letter >= first && letter <= last;
    };
    const bool too_long = (size == 3 && letter < 0x800) || (size == 4 && letter < 0x10000);
    const bool hidden = within(0, 0x1f) || within(0x7f, 0x9f) || letter == 0x61c ||
                        within(0x200b, 0x200f) || within(0x2028, 0x202e) ||
                        within(0x2060, 0x206f) || letter == 0xfeff;
    return too_long || hidden || within(0xd800, 0xdfff) || letter > 0x10ffff ? 0 : size;
  }

  vtr::net::stack* machine_;
  vtr::exec::executor* loop_;
  vtr::paged_buffer_pool<> buffers_{2048};
};
