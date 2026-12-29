// What a server says on the streams of HTTP/3 (RFC 9114), from their bytes in whatever pieces they
// come: the answer on a request's stream, and the server's own streams, of which the control
// stream alone has something to tell. No QUIC is here: http3.hpp feeds these.
//
// This side has no table for QPACK (RFC 9204), and says so, so every head is complete in itself.
#pragma once

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>
#include <vtr/http3/frame.hpp>
#include <vtr/qpack/decoder.hpp>
#include <vtr/quic/varint.hpp>

#include "answers.hpp"

namespace load {

using http3_error = vtr::http3::error_code;

// Where a head's fields are decoded. One for a thread: they are done with before the next head.
struct http3_fields {
  static constexpr std::size_t most = 128;
  std::vector<char> text = std::vector<char>(answer_reader::head_room);
  std::vector<vtr::qpack::field_line> lines = std::vector<vtr::qpack::field_line>(most);
};

// One answer, on the stream of its request.
class http3_answer {
public:
  // The next bytes of the stream. An error is one of the whole connection, and no_error none.
  http3_error feed(std::span<const std::byte> bytes, const right_answer& right, std::string* kept,
                   http3_fields& fields) {
    namespace type = vtr::http3::frame_type;
    using kind = vtr::http3::frame_piece::kind;
    while (!bytes.empty() && !bad_) {
      const vtr::http3::frame_piece piece = frames_.next(bytes);
      bytes = bytes.subspan(piece.used);
      if (piece.what == kind::more)
        break;
      if (piece.what == kind::header) {
        if (const http3_error wrong = misplaced(piece.type); wrong != http3_error::no_error)
          return wrong;
        head_.clear();
        if (piece.type == type::headers && piece.length > answer_reader::head_room)
          bad_ = true;
      }
      if (piece.type == type::data) {
        check_.add(right, {reinterpret_cast<const char*>(piece.bytes.data()), piece.bytes.size()},
                   kept);
        length_ += piece.bytes.size();
      } else if (piece.type == type::headers && !bad_) {
        // In one piece most often: then it is read where it lies.
        std::span<const std::byte> whole = piece.bytes;
        if (!piece.last || !head_.empty()) {
          head_.insert(head_.end(), piece.bytes.begin(), piece.bytes.end());
          whole = head_;
        }
        if (piece.last && !take_fields(whole, fields))
          return http3_error::qpack_decompression_failed;
      }
    }
    return http3_error::no_error;
  }

  // Its head has come.
  [[nodiscard]] bool begun() const noexcept { return begun_; }
  // What came is no answer, or its head is larger than head_room: the stream is of no more use.
  [[nodiscard]] bool bad() const noexcept { return bad_; }
  // For the stream's end: it is in the middle of a frame, which is an error of the connection
  // (7.1); or else, whether the answer is whole.
  [[nodiscard]] bool in_frame() const noexcept { return frames_.in_payload() || frames_.held(); }
  [[nodiscard]] bool whole() const noexcept {
    return begun_ && (!said_length_ || *said_length_ == length_);
  }
  [[nodiscard]] verdict judge(const right_answer& right) const { return check_.judge(right); }
  // The request that it is to, of a scenario.
  void expects(const call& one) noexcept { check_.expects(one); }
  [[nodiscard]] std::uint16_t status() const noexcept { return check_.status(); }

private:
  // A frame that may not come here (7.2).
  [[nodiscard]] http3_error misplaced(std::uint64_t which) const noexcept {
    namespace type = vtr::http3::frame_type;
    switch (which) {
    case type::headers:
      return trailers_ ? http3_error::frame_unexpected : http3_error::no_error;
    case type::data:
      return !begun_ || trailers_ ? http3_error::frame_unexpected : http3_error::no_error;
    case type::push_promise: // this side has allowed none
      return http3_error::id_error;
    case type::cancel_push:
    case type::settings:
    case type::goaway:
    case type::max_push_id:
      return http3_error::frame_unexpected;
    default:
      return vtr::http3::reserved_http2_frame(which) ? http3_error::frame_unexpected
                                                     : http3_error::no_error;
    }
  }

  // The answer's head, one before it (100 to 199), or the fields behind its content. False when
  // they cannot be read.
  bool take_fields(std::span<const std::byte> section, http3_fields& fields) {
    const auto got = vtr::qpack::decoder().decode(
        section, {fields.text, fields.lines, answer_reader::head_room, {}});
    if (!got || got->blocked)
      return false;
    if (got->overflow) {
      bad_ = true;
      return true;
    }
    std::optional<std::uint16_t> status;
    std::optional<std::uint64_t> length;
    for (const auto& [name, value] : std::span(fields.lines).first(got->count)) {
      const bool upper =
          std::any_of(name.begin(), name.end(), [](char c) { return c >= 'A' && c <= 'Z'; });
      if (name == ":status" && !status && !begun_) {
        status = number_of(value);
        bad_ = bad_ || !status;
      } else if (name.empty() || name.front() == ':' || upper) {
        bad_ = true;
      } else if (name == "content-length") {
        const std::optional<std::uint64_t> its = length_of(value);
        bad_ = bad_ || !its || (length && *length != *its);
        length = its;
      }
    }
    if (begun_) {
      trailers_ = true;
      return true;
    }
    bad_ = bad_ || !status || *status == 101; // 101: no other protocol is asked for (4.5)
    if (bad_ || *status < 200)
      return true;
    check_.begin(*status);
    begun_ = true;
    if (*status != 304) // which says the length of what it leaves out
      said_length_ = length;
    return true;
  }
  static std::optional<std::uint16_t> number_of(std::string_view text) noexcept {
    std::uint16_t out = 0;
    const auto read = std::from_chars(text.data(), text.data() + text.size(), out);
    if (text.size() != 3 || read.ec != std::errc{} || read.ptr != text.data() + 3 || out < 100)
      return std::nullopt;
    return out;
  }
  static std::optional<std::uint64_t> length_of(std::string_view text) noexcept {
    std::uint64_t out = 0;
    const char* const last = text.data() + text.size();
    const auto read = std::from_chars(text.data(), last, out);
    if (text.empty() || read.ec != std::errc{} || read.ptr != last)
      return std::nullopt;
    return out;
  }

  vtr::http3::frame_reader frames_;
  answer_check check_;
  std::vector<std::byte> head_;              // of a head in several pieces, what has come
  std::uint64_t length_ = 0;                 // bytes of the content so far
  std::optional<std::uint64_t> said_length_; // by its head
  bool begun_ = false;
  bool trailers_ = false;
  bool bad_ = false;
};

// The streams that a server opens itself: its control stream, the two of QPACK, on which nothing
// comes that this side needs, and any of a type that nobody knows (6.2.3).
class http3_server_streams {
public:
  // The next bytes of the stream `id`. As http3_answer::feed.
  http3_error feed(std::uint64_t id, std::span<const std::byte> bytes) {
    one_stream& its = stream_of(id);
    if (!its.typed) {
      while (!bytes.empty() && !its.typed) {
        its.cut[its.held++] = bytes.front();
        bytes = bytes.subspan(1);
        vtr::quic::reader reader(std::span<const std::byte>(its.cut).first(its.held));
        its.typed = reader.varint(its.type);
      }
      if (!its.typed)
        return http3_error::no_error;
      if (const http3_error wrong = greet(its); wrong != http3_error::no_error)
        return wrong;
    }
    // Of QPACK's encoder nothing can come but that it has no table, again and again; of its
    // decoder and of the unknown ones nothing that counts.
    if (its.type == vtr::http3::stream_type::qpack_encoder)
      return std::all_of(bytes.begin(), bytes.end(),
                         [](std::byte b) { return b == set_capacity_to_0; })
                 ? http3_error::no_error
                 : http3_error::qpack_encoder_stream_error;
    return its.type == vtr::http3::stream_type::control ? control(bytes) : http3_error::no_error;
  }
  // The stream has ended, or was reset.
  http3_error ended(std::uint64_t id) {
    const one_stream its = stream_of(id);
    std::erase_if(open_, [id](const one_stream& each) { return each.id == id; });
    return its.typed && its.type <= vtr::http3::stream_type::qpack_decoder &&
                   its.type != vtr::http3::stream_type::push
               ? http3_error::closed_critical_stream
               : http3_error::no_error;
  }

  // The first stream of this side's that the server will not answer, nor any after it (5.2).
  [[nodiscard]] std::optional<std::uint64_t> goaway() const noexcept { return goaway_; }

private:
  static constexpr std::byte set_capacity_to_0{0x20}; // RFC 9204 4.3.1
  static constexpr std::size_t most_settings = 1024;  // bytes; of those known there are 30 or so
  struct one_stream {
    std::uint64_t id = 0;
    std::uint64_t type = 0;
    std::array<std::byte, 8> cut{}; // of its type, while that has not come whole
    std::uint8_t held = 0;
    bool typed = false;
  };

  one_stream& stream_of(std::uint64_t id) {
    for (one_stream& each : open_)
      if (each.id == id)
        return each;
    open_.push_back({.id = id});
    return open_.back();
  }
  // A stream whose type has come.
  http3_error greet(const one_stream& its) noexcept {
    using namespace vtr::http3;
    if (its.type == stream_type::push) // this side has allowed none
      return http3_error::id_error;
    const auto same = std::count_if(open_.begin(), open_.end(), [&its](const one_stream& each) {
      return each.typed && each.type == its.type;
    });
    return its.type <= stream_type::qpack_decoder && same > 1 ? http3_error::stream_creation_error
                                                              : http3_error::no_error;
  }

  http3_error control(std::span<const std::byte> bytes) {
    namespace type = vtr::http3::frame_type;
    using kind = vtr::http3::frame_piece::kind;
    while (!bytes.empty()) {
      const vtr::http3::frame_piece piece = frames_.next(bytes);
      bytes = bytes.subspan(piece.used);
      if (piece.what == kind::more)
        break;
      const bool known = piece.type == type::settings || piece.type == type::goaway;
      if (piece.what == kind::header) {
        payload_.clear();
        if (const http3_error wrong = misplaced(piece.type); wrong != http3_error::no_error)
          return wrong;
        if (known && piece.length > most_settings)
          return http3_error::excessive_load;
      } else if (known) {
        payload_.insert(payload_.end(), piece.bytes.begin(), piece.bytes.end());
      }
      if (!piece.last || !known)
        continue;
      const http3_error wrong = piece.type == type::settings ? take_settings() : take_goaway();
      if (wrong != http3_error::no_error)
        return wrong;
    }
    return http3_error::no_error;
  }
  [[nodiscard]] http3_error misplaced(std::uint64_t which) const noexcept {
    namespace type = vtr::http3::frame_type;
    if (!greeted_)
      return which == type::settings ? http3_error::no_error : http3_error::missing_settings;
    switch (which) {
    case type::data:
    case type::headers:
    case type::push_promise:
    case type::settings:
    case type::max_push_id:
      return http3_error::frame_unexpected;
    case type::cancel_push:
      return http3_error::id_error;
    default:
      return vtr::http3::reserved_http2_frame(which) ? http3_error::frame_unexpected
                                                     : http3_error::no_error;
    }
  }
  http3_error take_settings() {
    greeted_ = true;
    vtr::http3::settings theirs;
    std::uint32_t seen = 0;
    vtr::quic::reader reader{std::span<const std::byte>(payload_)};
    while (!reader.rest().empty()) {
      std::uint64_t name = 0;
      std::uint64_t value = 0;
      if (!reader.varint(name) || !reader.varint(value))
        return http3_error::frame_error;
      const http3_error wrong = vtr::http3::apply_setting(theirs, name, value, seen);
      if (wrong != http3_error::no_error)
        return wrong;
    }
    return http3_error::no_error;
  }
  http3_error take_goaway() noexcept {
    std::uint64_t first = 0;
    if (!vtr::http3::read_integer_payload(payload_, first))
      return http3_error::frame_error;
    if (first % 4 != 0 || (goaway_ && first > *goaway_))
      return http3_error::id_error;
    goaway_ = first;
    return http3_error::no_error;
  }

  std::vector<one_stream> open_;
  // Of the control stream.
  vtr::http3::frame_reader frames_;
  std::vector<std::byte> payload_;
  std::optional<std::uint64_t> goaway_;
  bool greeted_ = false; // the settings have come
};

} // namespace load
