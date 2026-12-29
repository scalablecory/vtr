// EDNS(0) (RFC 6891): the OPT record of a question and of its answer. It says how long an
// answer may be over UDP, holds the upper half of the error code, and carries the two options
// that a question asked in private has: "tell nobody my network" (RFC 7871 7.1.2) and
// padding, which hides how long the name is (RFC 7830, RFC 8467).
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <vtr/dns/message.hpp>
#include <vtr/dns/resolver.hpp>

namespace vtr::dns {

inline constexpr std::uint16_t type_opt = 41;
inline constexpr std::uint16_t option_client_subnet = 8, option_padding = 12;
// The longest answer over UDP that is asked for: it crosses each IPv6 link whole, whose
// packets have 1,280 bytes at least, 48 of them for the headers of IPv6 and UDP.
inline constexpr std::uint16_t largest_whole_datagram = 1232;

// What a question's OPT record says.
struct edns_question {
  std::uint16_t answer_size = largest_whole_datagram; // the longest answer, 512 at least
  // Asked in private: with the two options, and padded to a multiple of `padded_to`. Only over
  // a stream that is encrypted (RFC 7830 6: "MUST NOT use this option if the DNS transport is
  // not encrypted").
  bool in_private = false;
  bool over_ipv6 = false; // what the packets go over, which the first option names
  static constexpr std::size_t padded_to = 128; // RFC 8467 4.1
};
// The longest question that build_question makes: a name of 255 bytes, padded.
inline constexpr std::size_t largest_question = 384;

// Builds a recursive question (RD set) for `host` and `type`, with an OPT record. Returns its
// size, 0 if `out` is too small: largest_question is always enough.
inline std::size_t build_question(std::span<std::byte> out, std::uint16_t id, const name& host,
                                  std::uint16_t type, const edns_question& opt) noexcept {
  constexpr std::size_t option_header = 4;
  std::array<std::byte, 8 + option_header + edns_question::padded_to> options{};
  std::size_t length = 0;
  if (opt.in_private) {
    writer w(options);
    w.u16(option_client_subnet);
    w.u16(4);
    w.u16(opt.over_ipv6 ? 2 : 1); // its family
    w.u16(0);                     // no bit of an address, for no bit
    // The padding is the last option (RFC 8467 4), of zeros (RFC 7830 3).
    constexpr std::size_t header_size = 12, question_rest = 4, opt_record = 11;
    const std::size_t before =
        header_size + host.size + question_rest + opt_record + w.size() + option_header;
    const std::size_t zeros =
        (edns_question::padded_to - before % edns_question::padded_to) % edns_question::padded_to;
    w.u16(option_padding);
    w.u16(static_cast<std::uint16_t>(zeros));
    length = w.size() + zeros;
  }
  writer w(out);
  w.write_header({id, flag_rd, 1, 0, 0, 1});
  w.write_question(host, type, class_in);
  // The root's name, the size as the class, and version 0 with no flags as the TTL.
  name root;
  root.size = 1;
  w.write_record(root, type_opt, std::max<std::uint16_t>(opt.answer_size, 512), 0,
                 std::span(options).first(length));
  return w.ok() ? w.size() : 0;
}

// What an answer's OPT record says.
struct edns_answer {
  std::uint8_t upper_code = 0; // of the error code, above the header's four bits
};
// The OPT record of a whole message, wherever it stands in the additional section; nullopt
// inside when it has none. nullopt outside when the message is malformed: two such records
// (RFC 6891 6.1.1), one with a name, or records that do not fit. Options are not looked at.
inline std::optional<std::optional<edns_answer>>
read_edns(std::span<const std::byte> message) noexcept {
  reader r(message);
  const auto h = r.read_header();
  if (!h)
    return std::nullopt;
  for (unsigned i = 0; i < h->qdcount; ++i)
    if (reader::question q; !r.read_question(q))
      return std::nullopt;
  std::optional<edns_answer> found;
  const unsigned before = unsigned{h->ancount} + h->nscount;
  for (unsigned i = 0; i < before + h->arcount; ++i) {
    reader::record record;
    if (!r.read_record(record))
      return std::nullopt;
    if (i < before || record.type != type_opt)
      continue;
    if (found || record.rname.size != 1)
      return std::nullopt;
    found = edns_answer{.upper_code = static_cast<std::uint8_t>(record.ttl >> 24)};
  }
  return std::optional(found);
}

// parse_response, which looks at the OPT record too: with an upper half of the code the answer is
// an error, whatever the header alone says. Its `code` is then 255 at most, 16 for BADVERS. An
// answer that was cut short is not looked at further.
inline std::optional<response> parse_edns_response(std::span<const std::byte> message,
                                                   std::uint16_t id, const name& host,
                                                   std::uint16_t type) noexcept {
  auto out = parse_response(message, id, host, type);
  if (!out || out->truncated)
    return out;
  const auto edns = read_edns(message);
  if (!edns)
    return std::nullopt;
  if (*edns && (*edns)->upper_code != 0) {
    const unsigned whole = unsigned{(*edns)->upper_code} << 4 | static_cast<unsigned>(out->code);
    *out = {.code = static_cast<rcode>(std::min(whole, 255u))};
  }
  return out;
}

// The questions of a resolver that asks with EDNS over UDP, by the name `questions` in its
// source of sockets.
struct edns_over_udp {
  // `out` is as long as the buffer for the answer will be.
  static std::size_t build(std::span<std::byte> out, std::uint16_t id, const name& host,
                           std::uint16_t type) noexcept {
    return build_question(out, id, host, type,
                          {.answer_size = static_cast<std::uint16_t>(
                               std::min<std::size_t>(out.size(), largest_whole_datagram))});
  }
  static std::optional<response> parse(std::span<const std::byte> message, std::uint16_t id,
                                       const name& host, std::uint16_t type) noexcept {
    return parse_edns_response(message, id, host, type);
  }
  // Whether `message`, which says `told`, comes from a server without EDNS that could not read
  // the question: a format error without an OPT record (RFC 6891 7; one with it finds fault with
  // the question itself), or "not implemented", which some say.
  static bool not_understood(std::span<const std::byte> message, const response& told) noexcept {
    if (told.code != rcode::format_error)
      return told.code == rcode::not_implemented;
    const auto edns = read_edns(message);
    return edns && !*edns;
  }
};

// `Sockets`, for a dns::resolver that is to ask with EDNS: an answer of up to 1,232 bytes then
// comes in one packet, and not cut short at 512. A lookup's first question to a server has the
// OPT record, and none that repeats it has. The buffers of the resolver's pool hold 1,232 bytes,
// or answers are asked for that fit them.
template <socket_source Sockets>
struct with_edns : Sockets {
  using questions = edns_over_udp;
  explicit with_edns(Sockets from) noexcept : Sockets(std::move(from)) {}
};

} // namespace vtr::dns
