// request_builder's per-token calls, inline in the kernel's pointer path (request_parser.hpp
// holds their contracts). Its checks of the special fields and of the whole head, and the
// copying of a token split across buffers, are compiled in src/request_parser.cpp.
#pragma once

#include <new>
#include <vtr/http/request_parser.hpp>

namespace vtr::http {

inline request_builder::request_builder(request_head& out, const limits& lim,
                                        alloc::arena& arena) noexcept
    : out_(&out), max_head_(lim.max_head), max_body_(lim.max_body), arena_(&arena) {
  out.clear();
}

inline request_builder::joined request_builder::whole(std::span<const char> piece, bool last,
                                                      std::string_view& out_token) noexcept {
  if (!joining_) [[likely]] {
    if (last) {
      out_token = {piece.data(), piece.size()};
      return joined::whole;
    }
    joining_ = true;
    copied_ = false;
    token_ = piece.data();
    token_size_ = piece.size();
    return joined::partial;
  }
  if (!copied_ && (piece.empty() || piece.data() == token_ + token_size_)) {
    token_size_ += piece.size(); // adjacent: the view grows
  } else if (const joined j = join_copy(piece); j == joined::full) {
    return j;
  }
  if (!last)
    return joined::partial;
  out_token = {token_, token_size_};
  joining_ = false;
  return joined::whole;
}

// A token's copy that does not fit: only a head longer than max_head joins more than
// max_head bytes into one token, and that head is refused as too large first; otherwise the
// arena is full.
inline constexpr refusal join_full{431, "request head too large", refusal::stage::entries};

inline refusal request_builder::method(std::span<const char> piece, bool last) noexcept {
  std::string_view token;
  if (const joined j = whole(piece, last, token); j != joined::whole)
    return j == joined::full ? join_full : refusal{};
  out_->method = token;
  return {};
}

inline refusal request_builder::target(std::span<const char> piece, bool last) noexcept {
  std::string_view token;
  if (const joined j = whole(piece, last, token); j != joined::whole)
    return j == joined::full ? join_full : refusal{};
  out_->target = token;
  return target_form();
}

inline refusal request_builder::version(unsigned major, unsigned minor) noexcept {
  if (major != 1)
    return {505, "unsupported HTTP version", refusal::stage::request_line};
  out_->version_minor = static_cast<std::uint8_t>(minor);
  out_->keep_alive = minor >= 1;
  return {};
}

inline refusal request_builder::name(std::span<const char> piece, bool last) noexcept {
  std::string_view token;
  if (const joined j = whole(piece, last, token); j != joined::whole)
    return j == joined::full ? join_full : refusal{};
  name_ = token;
  return {};
}

inline refusal request_builder::value(std::span<const char> piece, bool last) noexcept {
  std::string_view raw;
  if (const joined j = whole(piece, last, raw); j != joined::whole)
    return j == joined::full ? join_full : refusal{};
  while (!raw.empty() && (raw.front() == ' ' || raw.front() == '\t'))
    raw.remove_prefix(1);
  while (!raw.empty() && (raw.back() == ' ' || raw.back() == '\t'))
    raw.remove_suffix(1);
  if (const refusal r = add_field(name_, raw))
    return r;
  // Only names of the lengths of the fields with a meaning here are compared.
  const std::size_t length = name_.size();
  if (length != 4 && length != 6 && length != 10 && length != 14 && length != 17)
    return {};
  return special_field(name_, raw);
}

inline refusal request_builder::add_field(std::string_view name, std::string_view value) noexcept {
  const std::uint16_t count = out_->field_count;
  if (count == room_) [[unlikely]] {
    if (!grow_entries())
      return {431, "request header fields too large", refusal::stage::entries};
  }
  ::new (run_ + count) field{name, value};
  out_->fields = run_;
  out_->field_count = static_cast<std::uint16_t>(count + 1);
  return {};
}

} // namespace vtr::http
