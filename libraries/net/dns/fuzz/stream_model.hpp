// question_stream against a slow and plain model of it, over a script of bytes: questions asked
// and given up, answers in any order, late, too long, spoiled or made of anything, and the
// stream in pieces of any size. The fuzzer writes such scripts, and so does
// tests/dns_question_stream_model_test.cpp from random numbers.
//
// The model keeps the whole stream and reads it again from its beginning after each piece: which
// bytes are a message, whose answer it is, when, and whether the server broke the protocol. What a
// good answer says it takes from parse_edns_response. It knows no ID that comes back: a script
// asks fewer than 65,536 times.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>
#include <vtr/core/endian.hpp>
#include <vtr/dns/edns.hpp>
#include <vtr/dns/question_stream.hpp>
#include <vtr/random/siphash.hpp>

namespace stream_model {
using namespace vtr;
using bytes = std::vector<std::byte>;

inline constexpr std::array names{"a.example", "B.example", "b.example", "long.name.example"};

// Writes `links` CNAMEs from `host` on, the last one back to it when `in_a_loop`. Gives the name at
// their end.
inline dns::name write_links(dns::writer& out, const dns::name& host, unsigned links,
                             bool in_a_loop) {
  dns::name at = host;
  for (unsigned i = 0; i < links; ++i) {
    dns::name next = host;
    if (i + 1 < links || !in_a_loop)
      (void)next.assign(("link" + std::to_string(i)).c_str());
    out.write_record(at, dns::type_cname, dns::class_in, 60,
                     std::as_bytes(std::span(next.bytes).first(next.size)));
    at = next;
  }
  return at;
}

// What a script brought about, so that a test can see that it did.
struct tally {
  unsigned asked = 0, given_up = 0, answered = 0, late = 0, cut = 0, broken = 0;
  unsigned not_followed = 0; // answers with too many CNAMEs
  bool differs = false;      // the two disagree
};

class pair {
public:
  explicit pair(dns::carrier who_reads)
      : random_(random::key{3, 4}), line_(room_, who_reads, random_) {}

  void ask(std::size_t slot, std::size_t host, std::uint16_t type) {
    dns::name full;
    (void)full.assign(names[host % names.size()]);
    give_up(slot);
    questions_[slot] = std::make_unique<dns::stream_question>(full, type);
    line_.ask(*questions_[slot]);
    std::array<std::byte, 2 + dns::largest_question> packet;
    const auto sent = line_.to_send(packet);
    if (sent.size() < 14 || load_be16(sent.data()) != sent.size() - 2 ||
        by_id_.contains(load_be16(sent.data() + 2))) {
      seen.differs = true;
      return;
    }
    by_id_[load_be16(sent.data() + 2)] = asked_.size();
    in_slot_[slot] = asked_.size();
    asked_.push_back({.id = load_be16(sent.data() + 2), .host = full, .type = type});
    ++seen.asked;
  }
  void give_up(std::size_t slot) {
    if (!questions_[slot])
      return;
    seen.given_up += questions_[slot]->is_open();
    asked_[in_slot_[slot]].wanted = false;
    questions_[slot].reset();
  }
  // Puts on the wire an answer to a question that has been asked, or one that is wrong in one way.
  void answer(std::size_t which, std::uint8_t how, std::uint8_t more) {
    if (asked_.empty())
      return;
    const record& to = asked_[which % asked_.size()];
    std::array<std::byte, 1500> room{};
    dns::writer w{std::span(room).subspan(2)};
    const unsigned code = how % 16 == 1 ? more % 16 : 0;
    const unsigned opts = how % 16 == 2 ? more % 3 : 1;
    const bool bare = how % 16 == 3, wrong_type = how % 16 == 4;
    // CNAMEs before the address, the last of them back to the name itself in half of these.
    const unsigned links = how % 16 == 0 ? more % 24 : 0;
    w.write_header({static_cast<std::uint16_t>(to.id + (how % 16 == 5 ? more : 0)),
                    static_cast<std::uint16_t>(0x8180 | code | (how % 16 == 6 ? dns::flag_tc : 0)),
                    static_cast<std::uint16_t>(bare ? 0 : 1), static_cast<std::uint16_t>(links + 1),
                    0, static_cast<std::uint16_t>(opts)});
    if (!bare)
      w.write_question(to.host, wrong_type ? dns::type_txt : to.type, dns::class_in);
    std::array<std::byte, 1024> data{};
    data[3] = data[15] = static_cast<std::byte>(more);
    const std::span<const std::byte> zeros(data);
    const dns::name at = write_links(w, to.host, links, more >= 128);
    w.write_record(at, to.type, dns::class_in, 60, zeros.first(to.type == dns::type_a ? 4 : 16));
    dns::name root;
    root.size = 1;
    for (unsigned i = 0; i < opts; ++i)
      w.write_record(root, dns::type_opt, 1232, how % 16 == 7 ? std::uint32_t{more} << 24 : 0,
                     zeros.subspan(16, how % 16 >= 8 ? (how % 8) * 100u + more % 100 : 0u));
    store_be16(room.data(), static_cast<std::uint16_t>(w.size()));
    put(std::span<const std::byte>(room).first(2 + w.size()));
  }
  void put(std::span<const std::byte> anything) {
    wire_.insert(wire_.end(), anything.begin(), anything.end());
  }
  void spoil(std::size_t at, std::uint8_t with) {
    if (delivered_ < wire_.size())
      wire_[delivered_ + at % (wire_.size() - delivered_)] ^= static_cast<std::byte>(with);
  }
  // Gives both up to `size` bytes of the wire, and compares them.
  void deliver(std::size_t size) {
    size = std::min(size, wire_.size() - delivered_);
    while (size != 0 && !broken_) {
      const auto room = line_.space();
      if (room.empty()) {
        seen.differs = true;
        return;
      }
      const std::size_t piece = std::min(size, room.size());
      std::memcpy(room.data(), wire_.data() + delivered_, piece);
      delivered_ += piece;
      size -= piece;
      const bool good = line_.received(piece);
      read_again();
      seen.differs |= good == broken_;
      seen.broken += broken_;
      compare();
    }
  }
  [[nodiscard]] bool done() const noexcept { return broken_ || seen.differs; }

  tally seen;

private:
  struct record {
    std::uint16_t id;
    dns::name host;
    std::uint16_t type;
    bool wanted = true;
    std::optional<dns::response> told{};
  };

  // The messages from the beginning; those that were not there the last time are looked at.
  void read_again() {
    const auto all = std::span<const std::byte>(wire_).first(delivered_);
    std::size_t at = 0, count = 0;
    while (!broken_ && all.size() - at >= 2) {
      const std::size_t length = load_be16(all.data() + at);
      const auto rest = all.subspan(at + 2);
      const bool fits = 2 + length <= room_.size();
      if (length < 12) {
        broken_ = true;
        return;
      }
      const std::size_t looked_at = fits ? length : 12 + 255 + 4; // else to its question's end
      if (rest.size() < looked_at)
        return;
      if (count++ == messages_) {
        ++messages_;
        look_at(rest.first(looked_at), fits);
      }
      if (rest.size() < length)
        return;
      at += 2 + length;
    }
  }
  void look_at(std::span<const std::byte> message, bool fits) {
    const auto to = by_id_.find(load_be16(message.data()));
    if (to == by_id_.end() || (std::to_integer<unsigned>(message[2]) & 0x80) == 0) {
      broken_ = true;
      return;
    }
    record& asked = asked_[to->second];
    if (!asked.wanted || asked.told) {
      ++seen.late;
      return;
    }
    const unsigned code = std::to_integer<unsigned>(message[3]) & 0xf;
    if (load_be16(message.data() + 4) == 0) { // without the question: 0 and 3 speak of a name
      asked.told =
          dns::response{.code = static_cast<dns::rcode>(code == 0 || code == 3 ? 2 : code)};
    } else if (!is_for(message, asked)) {
      broken_ = true;
    } else if (!fits) {
      ++seen.cut;
      asked.told = dns::response{.truncated = true};
    } else {
      asked.told = dns::parse_edns_response(message, asked.id, asked.host, asked.type);
      broken_ = !asked.told;
      seen.differs |= broken_ && is_whole(message);
      seen.not_followed +=
          asked.told && asked.told->code == dns::rcode::server_failure && code == 0;
    }
    seen.answered += asked.told.has_value();
  }
  // Whether it answers a query (opcode 0), and repeats the question that was asked.
  static bool is_for(std::span<const std::byte> message, const record& asked) {
    dns::reader r(message);
    r.seek(12);
    dns::reader::question what;
    return (std::to_integer<unsigned>(message[2]) & 0x78) == 0 &&
           load_be16(message.data() + 4) == 1 && r.read_question(what) &&
           equal(what.qname, asked.host) && what.type == asked.type && what.qclass == 1;
  }
  // Whether every record can be read, a CNAME's name too, and there is one OPT record at most, of
  // the root. The server then kept to the protocol, whatever it says.
  static bool is_whole(std::span<const std::byte> message) {
    dns::reader r(message);
    const dns::header head = *r.read_header();
    dns::reader::question what;
    if (!r.read_question(what))
      return false;
    unsigned opts = 0;
    for (unsigned i = 0; i < 0u + head.ancount + head.nscount + head.arcount; ++i) {
      dns::reader::record one;
      if (!r.read_record(one))
        return false;
      if (one.type == dns::type_opt && (++opts > 1 || one.rname.size != 1))
        return false;
      if (dns::name to; one.type == dns::type_cname) {
        dns::reader inside(message);
        inside.seek(r.offset() - one.rdata.size());
        if (!inside.read_name(to) || inside.offset() > r.offset())
          return false;
      }
    }
    return true;
  }
  void compare() {
    for (std::size_t slot = 0; slot < questions_.size(); ++slot) {
      if (!questions_[slot])
        continue;
      const auto& here = questions_[slot]->answer();
      const auto& there = asked_[in_slot_[slot]].told;
      seen.differs |=
          here.has_value() != there.has_value() || questions_[slot]->is_open() == here.has_value();
      if (here && there)
        seen.differs |= here->code != there->code || here->truncated != there->truncated ||
                        here->count != there->count || here->addresses != there->addresses;
    }
  }

  std::array<std::byte, dns::question_stream::least_room> room_{};
  random::generator random_;
  dns::question_stream line_;
  std::array<std::unique_ptr<dns::stream_question>, 8> questions_; // gone before the line, or not
  std::array<std::size_t, 8> in_slot_{};
  std::vector<record> asked_;
  std::map<std::uint16_t, std::size_t> by_id_;
  bytes wire_;
  std::size_t delivered_ = 0, messages_ = 0;
  bool broken_ = false;
};

// Runs a script until its end or the stream's. `differs` when the two disagree.
inline tally run(std::span<const std::byte> script) {
  const auto next = [&]() -> std::uint8_t {
    if (script.empty())
      return 0;
    const auto first = std::to_integer<std::uint8_t>(script.front());
    script = script.subspan(1);
    return first;
  };
  pair both(next() % 2 != 0 ? dns::carrier::encrypted : dns::carrier::in_the_clear);
  // An answer can be 1,500 bytes and the model reads all again: this bounds the work.
  for (unsigned steps = 0; steps < 300 && !script.empty() && !both.done(); ++steps) {
    const std::uint8_t what = next();
    switch (what % 8) {
    case 0:
    case 1:
      both.ask(what / 16u % 8, next(), what & 8 ? dns::type_aaaa : dns::type_a);
      break;
    case 2:
      both.give_up(what / 16u % 8);
      break;
    case 3:
    case 4: {
      const std::uint8_t which = next(), how = next();
      both.answer(which, how, next());
      break;
    }
    case 5: {
      const std::size_t size = std::min<std::size_t>(what / 8u, script.size());
      both.put(script.first(size));
      script = script.subspan(size);
      break;
    }
    case 6: {
      const std::uint8_t at = next();
      if (what >= 192) // most spoiled streams end at once
        both.spoil(at, next());
      break;
    }
    default:
      both.deliver(what < 128 ? 1u + what / 8u : 40u * (what / 8u));
      break;
    }
  }
  if (!both.done())
    both.deliver(static_cast<std::size_t>(-1));
  return both.seen;
}

} // namespace stream_model
