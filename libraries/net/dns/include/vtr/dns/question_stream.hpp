// Questions and answers over one stream (RFC 7766, and RFC 7858 where it is encrypted): many
// questions under way at once, each with its length before it, and answers in any order and in
// pieces of any size. It does no I/O and takes no memory: it writes into the caller's buffer
// and reads from the caller's.
//
//   dns::question_stream line(incoming, dns::carrier::encrypted, random);
//   dns::stream_question www("www.example.com", dns::type_aaaa);
//   line.ask(www);
//   ... write line.to_send(outgoing) until it is empty
//   while (!www.answer()) {
//     ... read n bytes into line.space()
//     if (n == 0 || !line.received(n))
//       break; // the stream has ended, or this is no DNS
//   }
//
// What the server sends is not trusted: a stream on which it breaks the protocol is of no more
// use (`received` is false).
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <string_view>
#include <vtr/core/endian.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/core/intrusive.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/dns/edns.hpp>
#include <vtr/dns/host_text.hpp>
#include <vtr/dns/message.hpp>
#include <vtr/dns/resolver.hpp>
#include <vtr/random/generator.hpp>

namespace vtr::dns {

// Who can read the stream, which the stream itself cannot see. Over an encrypted one a
// question is padded, and asks the server to tell nobody whose it is; in the clear neither is
// of use, and the first is not allowed (RFC 7830 6).
enum class carrier : std::uint8_t { in_the_clear, encrypted };

// One question for the addresses of a name. It is the caller's, and in one question_stream at
// most. Destroyed before its answer has come, it is given up, and the stream goes on.
class stream_question : public auto_unlink_hook {
public:
  // `type` is type_a or type_aaaa.
  // Throws: invalid_argument for another type, and for what no name can be: empty, longer than 253
  // letters, or with an empty label or one over 63. The letters are not looked at, and an
  // address is asked for like a name: resolver answers that one itself.
  stream_question(std::string_view host, std::uint16_t type) : type_(type) {
    const host_text text(host);
    if (address_size() == 0 || text.c_str() == nullptr || !name_.assign(text.c_str()))
      raise<invalid_argument>();
  }
  stream_question(const name& host, std::uint16_t type) : name_(host), type_(type) {
    if (address_size() == 0 || host.size == 0) // a name that nobody has filled
      raise<invalid_argument>();
  }
  stream_question(const stream_question&) = delete;
  stream_question& operator=(const stream_question&) = delete;

  // What the server said, once it has. With `truncated` set it said more than fits: into the
  // stream's room, or by its own word.
  [[nodiscard]] const std::optional<response>& answer() const noexcept { return answer_; }
  // Whether it is in a stream, and its answer is not here.
  [[nodiscard]] bool is_open() const noexcept { return linked(); }

private:
  friend class question_stream;
  [[nodiscard]] std::size_t address_size() const noexcept { return detail::address_size(type_); }

  name name_;
  std::uint16_t type_;
  std::uint16_t id_ = 0; // once it is sent
  std::optional<response> answer_;
};

// The questions of one stream and what it has brought. A new stream takes a new one.
class question_stream {
public:
  // The least `room`: any answer of 512 bytes.
  static constexpr std::size_t least_room = 2 + 512;

  // Answers are put together in `room`, which outlives this: a longer one is skipped, and its
  // question gets a `truncated` answer. `random` gives the first ID and is not kept.
  question_stream(std::span<std::byte> room, carrier who_reads, random::generator& random) noexcept
      : room_(room), first_id_(static_cast<std::uint16_t>(random.next32())),
        in_private_(who_reads == carrier::encrypted) {
    VTR_ASSERT(room.size() >= least_room);
  }
  question_stream(const question_stream&) = delete;
  question_stream& operator=(const question_stream&) = delete;
  // The questions that are still open can be asked on another stream.
  ~question_stream() {
    while (waiting_.pop_front() != nullptr)
      ;
    while (sent_.pop_front() != nullptr)
      ;
  }

  // The stream goes over IPv6, which a question in private says; else over IPv4.
  void goes_over_ipv6() noexcept { over_ipv6_ = true; }

  // `question` leaves with the next to_send(). It is in no stream now; an answer that it has
  // is forgotten. It may be destroyed at any time.
  void ask(stream_question& question) noexcept {
    question.answer_.reset();
    waiting_.push_back(question);
  }
  // Writes what is to be sent into `packet` and gives that part of it, for one write. As many
  // questions as fit, and the others wait: it is called again until it gives nothing. One
  // question always fits into 2 + largest_question bytes, which `packet` has at least.
  [[nodiscard]] std::span<const std::byte> to_send(std::span<std::byte> packet) noexcept;

  // Where the next bytes of the stream go; never empty until received() is false.
  [[nodiscard]] std::span<std::byte> space() noexcept { return room_.subspan(have_); }
  // `size` bytes have come into space(), more than 0: a read of none is the stream's end. Gives
  // their answers to the questions. False when the server broke the protocol: it answered what
  // nobody asked, or sent no DNS. Then this and the stream are done. What is still open can be
  // asked on another one once this object is destroyed.
  [[nodiscard]] bool received(std::size_t size) noexcept;

  // Whether a question has no answer yet.
  [[nodiscard]] bool has_open() const noexcept { return !waiting_.empty() || !sent_.empty(); }

private:
  static constexpr std::size_t header_size = 12, every_id = 65'536;
  // Of a message that does not fit: the header and the longest question.
  static constexpr std::size_t to_question_end = header_size + max_name + 4;
  static_assert(2 + to_question_end <= least_room);

  [[nodiscard]] stream_question* with_id(std::uint16_t id) noexcept {
    for (stream_question& each : sent_)
      if (each.id_ == id)
        return &each;
    return nullptr;
  }
  static void finish(stream_question& done, const response& said) noexcept {
    intrusive_list<stream_question>::erase(done);
    done.answer_ = said;
  }
  // `message` has a header at least; when `cut`, it is the first to_question_end bytes. False
  // when it breaks the protocol.
  bool take(std::span<const std::byte> message, bool cut) noexcept;

  std::span<std::byte> room_;
  std::size_t have_ = 0; // bytes of a message that has begun
  std::size_t skip_ = 0; // bytes to come of one that is too long
  intrusive_list<stream_question> waiting_, sent_;
  std::uint32_t used_ = 0; // IDs from first_id_ on, every_id at most
  std::uint16_t first_id_;
  std::uint16_t next_ = 0; // the next one, counted from first_id_
  bool in_private_;
  bool over_ipv6_ = false;
  bool broken_ = false;
};

inline std::span<const std::byte> question_stream::to_send(std::span<std::byte> packet) noexcept {
  VTR_ASSERT(packet.size() >= 2 + largest_question);
  std::size_t size = 0;
  while (!waiting_.empty() && packet.size() - size >= 2 + largest_question) {
    // Counting up, an ID comes back after 65,536 questions. One that is still open is not used
    // twice (RFC 7766 6.2.1).
    std::size_t tried = 0;
    while (with_id(static_cast<std::uint16_t>(first_id_ + next_)) != nullptr && ++tried < every_id)
      ++next_;
    if (tried == every_id)
      break; // so many are open: this one waits for an answer
    stream_question& next = waiting_.front();
    next.id_ = static_cast<std::uint16_t>(first_id_ + next_);
    used_ = std::max(used_, std::uint32_t{next_} + 1);
    ++next_;
    const auto to = packet.subspan(size);
    const std::size_t length =
        in_private_ ? build_question(to.subspan(2), next.id_, next.name_, next.type_,
                                     {.answer_size = static_cast<std::uint16_t>(
                                          std::min<std::size_t>(room_.size() - 2, 65'535)),
                                      .in_private = true,
                                      .over_ipv6 = over_ipv6_})
                    : build_query(to.subspan(2), next.id_, next.name_, next.type_);
    store_be16(to.data(), static_cast<std::uint16_t>(length));
    size += 2 + length;
    intrusive_list<stream_question>::erase(next);
    sent_.push_back(next);
  }
  return packet.first(size);
}

inline bool question_stream::received(std::size_t size) noexcept {
  VTR_ASSERT(size <= space().size());
  have_ += size;
  std::size_t at = 0;
  while (!broken_) {
    const std::size_t skipped = std::min(skip_, have_ - at);
    skip_ -= skipped;
    at += skipped;
    const auto here = room_.first(have_).subspan(at);
    if (here.size() < 2)
      break;
    const std::size_t length = load_be16(here.data());
    if (length < header_size) {
      broken_ = true;
    } else if (2 + length > room_.size()) {
      if (here.size() < 2 + to_question_end)
        break;
      broken_ = !take(here.subspan(2, to_question_end), true);
      skip_ = 2 + length;
    } else {
      if (here.size() < 2 + length)
        break;
      broken_ = !take(here.subspan(2, length), false);
      at += 2 + length;
    }
  }
  have_ -= at;
  if (at != 0 && have_ != 0)
    std::memmove(room_.data(), room_.data() + at, have_);
  return !broken_;
}

inline bool question_stream::take(std::span<const std::byte> message, bool cut) noexcept {
  reader from(message);
  const header head = *from.read_header();
  if (!head.is_response() || static_cast<std::uint16_t>(head.id - first_id_) >= used_)
    return false;
  stream_question* const asked = with_id(head.id);
  if (asked == nullptr)
    return true; // a late answer, to one that was given up
  if (head.qdcount == 0) {
    // An answer without the question in it is matched by its ID alone (RFC 7766 7). That is how a
    // server says that it could not read one: only its error is taken, not a word on the name.
    const auto code = static_cast<rcode>(head.flags & 0xf);
    const bool is_error = code != rcode::no_error && code != rcode::name_error;
    finish(*asked, {.code = is_error ? code : rcode::server_failure});
    return true;
  }
  if (cut) {
    // The question is checked here too, as parse_response does it for a whole one.
    reader::question same;
    if (head.opcode() != 0 || head.qdcount != 1 || !from.read_question(same) ||
        !equal(same.qname, asked->name_) || same.type != asked->type_ || same.qclass != class_in)
      return false;
    finish(*asked, {.truncated = true});
    return true;
  }
  const auto said = parse_edns_response(message, head.id, asked->name_, asked->type_);
  if (!said)
    return false;
  finish(*asked, *said);
  return true;
}

} // namespace vtr::dns
