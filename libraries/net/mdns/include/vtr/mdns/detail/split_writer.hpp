// Writes a DNS message that may be too large for one datagram as several (RFC 6762 17: only a
// message of a single record may be larger than the link's MTU). Part of responder.hpp.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <vtr/core/endian.hpp>
#include <vtr/dns/message.hpp>

namespace vtr::mdns::detail {

// One datagram of a message, with dns::writer's functions. The whole message is written to it
// each time: the header, which has the counts of the whole, then every record. It keeps the
// records from the `first` on for as long as they fit. finish() puts the counts of what it
// kept into the header, and next() says where the following datagram begins.
//
// A response that repeats its question answers a host of conventional DNS, which takes one
// datagram: there is no next one then, and the TC bit says that answers are missing (18.5).
class split_writer {
public:
  split_writer(std::span<std::byte> out, unsigned first) noexcept
      : out_(out), w_(out), first_(first) {}

  void write_header(const dns::header& h) noexcept {
    whole_ = h;
    w_.write_header(h);
  }
  void write_question(const dns::name& n, std::uint16_t type, std::uint16_t qclass) noexcept {
    w_.write_question(n, type, qclass);
  }
  void write_record(const dns::name& n, std::uint16_t type, std::uint16_t rclass, std::uint32_t ttl,
                    std::span<const std::byte> rdata) noexcept {
    const unsigned index = seen_++;
    if (index < first_ || end_ != index)
      return;
    if (n.size + 10 + rdata.size() > out_.size() - w_.size())
      return;
    w_.write_record(n, type, rclass, ttl, rdata);
    ++end_;
  }

  // After the last record. False when not even one record fits, or not the questions.
  [[nodiscard]] bool finish() noexcept {
    const bool one_reply = whole_.qdcount != 0 && whole_.is_response();
    if (!w_.ok() || (end_ == first_ && !one_reply))
      return false;
    // How many of the kept records are among the `size` from `begin` on.
    const auto kept = [&](unsigned begin, unsigned size) {
      const unsigned from = std::max(begin, first_), to = std::min(begin + size, end_);
      return static_cast<std::uint16_t>(to > from ? to - from : 0);
    };
    const unsigned an = whole_.ancount, ns = whole_.nscount;
    std::uint16_t answers = kept(0, an), extra = kept(an + ns, whole_.arcount);
    // A datagram of additional records alone is an answer that nobody asked for (6).
    if (answers == 0 && first_ != 0)
      std::swap(answers, extra);
    store_be16(out_.data() + 6, answers);
    store_be16(out_.data() + 8, kept(an, ns));
    store_be16(out_.data() + 10, extra);
    if (one_reply && end_ < an)
      store_be16(out_.data() + 2, static_cast<std::uint16_t>(whole_.flags | truncated));
    more_ = end_ < seen_ && !one_reply;
    return true;
  }
  // The first record of the following datagram, or 0 when this was the last one.
  // Whether this is a question without records, which finish() takes for a record that did not
  // fit.
  [[nodiscard]] bool asks_only() const noexcept { return w_.ok() && seen_ == 0; }
  [[nodiscard]] unsigned next() const noexcept { return more_ ? end_ : 0; }
  [[nodiscard]] std::size_t size() const noexcept { return w_.size(); }

private:
  static constexpr std::uint16_t truncated = 0x0200; // TC (RFC 1035 4.1.1)

  std::span<std::byte> out_;
  dns::writer w_;
  dns::header whole_{};   // as given: the counts of the whole message
  unsigned first_;        // the first record of this datagram
  unsigned end_ = first_; // one past the last that it holds
  unsigned seen_ = 0;     // the records written to it so far
  bool more_ = false;
};

} // namespace vtr::mdns::detail
