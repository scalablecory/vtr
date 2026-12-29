// What a name server puts on a stream, for the tests of question_stream: messages behind their
// lengths, made from the questions that the code under test sent.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>
#include <vtr/core/endian.hpp>
#include <vtr/dns/edns.hpp>
#include <vtr/dns/question_stream.hpp>
#include <vtr/testing/testing.hpp>

#include "../fuzz/stream_model.hpp"

namespace stream_messages {
using namespace vtr;

using bytes = std::vector<std::byte>;

struct asked {
  dns::header head;
  dns::reader::question what;
  bytes whole; // without its length
};

// The questions of a write, each behind its length.
inline std::vector<asked> questions_in(std::span<const std::byte> sent) {
  std::vector<asked> out;
  while (!sent.empty()) {
    REQUIRE(sent.size() >= 2);
    const std::size_t length = load_be16(sent.data());
    REQUIRE(sent.size() >= 2 + length);
    asked one;
    one.whole.assign(sent.begin() + 2, sent.begin() + 2 + static_cast<std::ptrdiff_t>(length));
    dns::reader r(one.whole);
    const auto head = r.read_header();
    REQUIRE(head.has_value());
    one.head = *head;
    REQUIRE(r.read_question(one.what));
    out.push_back(std::move(one));
    sent = sent.subspan(2 + length);
  }
  return out;
}

// What an answer says, beside the ID and the question that it is for.
struct saying {
  std::uint32_t address = 0x0a000001; // of 4 bytes, the last ones of an IPv6 address
  std::uint16_t code = 0;             // 12 bits: the upper 8 go into the OPT record
  unsigned opt_records = 1;
  std::size_t padding = 0; // so many bytes in a padding option
  std::byte padded_with{};
  unsigned links = 0;     // CNAMEs before the address
  bool in_a_loop = false; // the last of them goes back to the name
  bool with_question = true, truncated = false;
};

// One message behind its length.
inline bytes answer(std::uint16_t id, const dns::name& host, std::uint16_t type,
                    const saying& what = {}) {
  bytes option;
  if (what.padding != 0) {
    option.assign(4 + what.padding, what.padded_with);
    store_be16(option.data(), dns::option_padding);
    store_be16(option.data() + 2, static_cast<std::uint16_t>(what.padding));
  }
  std::array<std::byte, 6000> room{};
  dns::writer w{std::span(room).subspan(2)};
  const bool good = what.code == 0 && what.with_question && !what.truncated;
  const auto flags =
      static_cast<std::uint16_t>(dns::flag_qr | dns::flag_rd | dns::flag_ra |
                                 (what.truncated ? dns::flag_tc : 0) | (what.code & 0xf));
  w.write_header({id, flags, static_cast<std::uint16_t>(what.with_question ? 1 : 0),
                  static_cast<std::uint16_t>(good ? what.links + 1 : 0), 0,
                  static_cast<std::uint16_t>(what.opt_records)});
  if (what.with_question)
    w.write_question(host, type, dns::class_in);
  if (good) {
    std::array<std::byte, 16> data{};
    const std::size_t size = type == dns::type_aaaa ? 16 : 4;
    store_be32(data.data() + size - 4, what.address);
    const dns::name at = stream_model::write_links(w, host, what.links, what.in_a_loop);
    w.write_record(at, type, dns::class_in, 60, std::span(data).first(size));
  }
  dns::name root;
  root.size = 1;
  for (unsigned i = 0; i < what.opt_records; ++i)
    w.write_record(root, dns::type_opt, 1232, static_cast<std::uint32_t>(what.code >> 4) << 24,
                   option);
  REQUIRE(w.ok());
  store_be16(room.data(), static_cast<std::uint16_t>(w.size()));
  return {room.begin(), room.begin() + 2 + static_cast<std::ptrdiff_t>(w.size())};
}
inline bytes answer(const asked& to, const saying& what = {}) {
  return answer(to.head.id, to.what.qname, to.what.type, what);
}

// Gives `stream` to the line in pieces of `piece` bytes. False as soon as it is.
inline bool feed(dns::question_stream& line, std::span<const std::byte> stream,
                 std::size_t piece = 65'536) {
  while (!stream.empty()) {
    const auto room = line.space();
    REQUIRE(!room.empty());
    const std::size_t size = std::min({piece, room.size(), stream.size()});
    std::memcpy(room.data(), stream.data(), size);
    if (!line.received(size))
      return false;
    stream = stream.subspan(size);
  }
  return true;
}

inline std::uint32_t address_in(const dns::stream_question& of) {
  REQUIRE(of.answer().has_value());
  REQUIRE(of.answer()->count == 1);
  // The last four bytes of the family's length are where answer() put them.
  const auto& first = of.answer()->addresses[0];
  const std::uint32_t at_end = load_be32(first.data() + 12);
  return at_end != 0 ? at_end : load_be32(first.data());
}

} // namespace stream_messages
