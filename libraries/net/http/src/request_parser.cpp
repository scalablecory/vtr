// request_builder's calls off the kernel's pointer path (request_parser.hpp holds their
// contracts): the special fields, the checks of the whole head, the entries' blocks, the
// copy of a token cut by a seam, and rebase. A source of its own, so a program that parses
// with head_parser alone links none of it.
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <vtr/http/detail/field_rules.hpp>
#include <vtr/http/request_parser.hpp>

namespace vtr::http {
namespace {

constexpr refusal bad_request(const char* why, refusal::stage at) noexcept {
  return {400, why, at};
}

// Moves `view` from [from, from + size) to `to` when it lies there.
void move_view(std::string_view& view, const char* from, std::size_t size,
               const char* to) noexcept {
  const auto at = reinterpret_cast<std::uintptr_t>(view.data());
  const auto begin = reinterpret_cast<std::uintptr_t>(from);
  if (at >= begin && at - begin < size)
    view = {to + (at - begin), view.size()};
}

} // namespace

// RFC 9112 3.2: origin-form, absolute-form, authority-form for CONNECT, asterisk-form for
// OPTIONS.
refusal request_builder::target_form() const noexcept {
  const std::string_view target = out_->target, method = out_->method;
  if (target[0] != '/' && !(target == "*" && method == "OPTIONS") &&
      !target.starts_with("http://") && !target.starts_with("https://") && method != "CONNECT")
    return bad_request("invalid request target", refusal::stage::request_line);
  return {};
}

refusal request_builder::special_field(std::string_view name, std::string_view value) noexcept {
  constexpr auto field_stage = refusal::stage::field;
  request_head& out = *out_;
  if (iequal(name, "content-length")) {
    std::uint64_t n = 0;
    if (!parse_decimal(value, n))
      return bad_request("invalid content-length", field_stage);
    if (have_length_ && n != out.content_length)
      return bad_request("conflicting content-length", field_stage);
    have_length_ = true;
    out.content_length = n;
  } else if (iequal(name, "transfer-encoding")) {
    have_te_ = true;
    each_list_item(value, [&](std::string_view coding) {
      if (chunked_)
        after_chunked_ = true; // anything after chunked, including a second chunked
      else if (iequal(coding, "chunked"))
        chunked_ = true;
      else if (!coding.empty())
        te_other_ = true;
    });
  } else if (iequal(name, "host")) {
    ++hosts_;
    out.host = value;
  } else if (iequal(name, "connection")) {
    each_list_item(value, [&](std::string_view option) {
      if (iequal(option, "close"))
        out.keep_alive = false;
      else if (iequal(option, "keep-alive") && out.version_minor == 0)
        out.keep_alive = true;
    });
  } else if (iequal(name, "expect")) {
    if (!iequal(value, "100-continue"))
      return {417, "unsupported expectation", field_stage};
    out.expect_continue = out.version_minor >= 1;
  }
  return {};
}

// head_parser's entry budget: the head's bytes plus an entry per line feed within max_head,
// the count within its type, and the entries in the arena (the ones not yet taken are
// taken here, as head_parser takes them all at once).
bool request_builder::entries_fit(std::size_t lines, std::size_t head_bytes) noexcept {
  const std::size_t budget = max_head_;
  if (entries_failed_ || lines > UINT32_MAX || head_bytes > budget ||
      lines > (budget - head_bytes) / field_entry_bytes)
    return false;
  const std::size_t taken = room_;
  return lines <= taken ||
         arena_->allocate((lines - taken) * sizeof(field), alignof(field)) != nullptr;
}

// The entries come in blocks that double. The first has an entry per line_guess_bytes of what
// followed the request line in its buffer (fields_ahead; a field line's usual size), at least
// min_first and at most max_first: a head that arrived whole takes about its field count at once,
// and one cut early (by a seam after the request line, or a short first read) takes a block as
// large as a small head needs rather than growing from one. A block grows in place when it is the
// arena's newest allocation (arena::extend), else moves to a new one. When the arena cannot hold
// the doubled block, by one entry, so a head is refused only when the arena cannot hold its next
// entry.
bool request_builder::grow_entries() noexcept {
  constexpr std::size_t line_guess_bytes = 64, min_first = 8, max_first = 16;
  const std::size_t room = room_;
  if (room == UINT32_MAX) {
    entries_failed_ = true;
    return false;
  }
  const std::size_t first =
      std::clamp<std::size_t>(ahead_ / line_guess_bytes, min_first, max_first);
  const std::size_t wanted[2] = {room == 0 ? first : std::min<std::size_t>(2 * room, UINT32_MAX),
                                 room + 1};
  for (const std::size_t want : wanted) {
    if (room != 0 && arena_->extend(run_, room * sizeof(field), want * sizeof(field))) {
      room_ = static_cast<std::uint32_t>(want);
      return true;
    }
    void* block = arena_->allocate(want * sizeof(field), alignof(field));
    if (block == nullptr)
      continue;
    if (out_->field_count != 0)
      std::memcpy(block, run_, out_->field_count * sizeof(field));
    run_ = static_cast<field*>(block);
    room_ = static_cast<std::uint32_t>(want);
    return true;
  }
  entries_failed_ = true;
  return false;
}

refusal request_builder::finish() noexcept {
  constexpr auto head_stage = refusal::stage::head;
  request_head& out = *out_;
  if (out.version_minor >= 1 && hosts_ != 1)
    return bad_request(hosts_ != 0 ? "multiple host fields" : "missing host", head_stage);
  if (hosts_ > 1)
    return bad_request("multiple host fields", head_stage);
  if (!valid_host(out.host))
    return bad_request("invalid host", head_stage);
  // CONNECT takes authority-form, a host and a port (RFC 9110 9.3.6: 400 for an empty or
  // invalid port).
  if (out.method == "CONNECT") {
    const auto colon = out.target.rfind(':');
    const std::string_view port =
        colon == std::string_view::npos ? std::string_view{} : out.target.substr(colon + 1);
    std::uint64_t p = 0;
    if (colon == 0 || port.empty() || port.size() > 5 || !parse_decimal(port, p) || p == 0 ||
        p > 65535 || !valid_host(out.target))
      return bad_request("invalid CONNECT target", head_stage);
  }
  // Absolute-form: the target's authority is the host; the Host field is ignored (RFC 9112
  // 3.2.2). Userinfo in it is an error (RFC 9110 4.2.4).
  if (const auto scheme = out.target.find("://");
      scheme != std::string_view::npos && out.target[0] != '/') {
    std::string_view authority = out.target.substr(scheme + 3);
    authority = authority.substr(0, authority.find_first_of("/?#"));
    if (authority.empty() || authority.find('@') != std::string_view::npos ||
        !valid_host(authority))
      return bad_request("invalid request target", head_stage);
    out.host = authority;
  }
  if (have_te_) {
    if (out.version_minor == 0)
      return bad_request("transfer-encoding in HTTP/1.0", head_stage);
    if (have_length_)
      return bad_request("both transfer-encoding and content-length", head_stage);
    // Chunked not final: the length cannot be determined (RFC 9112 6.3, MUST 400). Final
    // chunked after codings we do not implement: 501 (6.1).
    if (!chunked_ || after_chunked_)
      return te_other_ && !chunked_ ? refusal{501, "unsupported transfer coding", head_stage}
                                    : bad_request("chunked must be the final coding", head_stage);
    if (te_other_)
      return {501, "unsupported transfer coding", head_stage};
    out.body = framing::chunked;
  } else if (have_length_) {
    if (out.content_length > max_body_)
      return {413, "content too large", head_stage};
    out.body = out.content_length != 0 ? framing::length : framing::none;
  }
  return {};
}

// A piece that does not follow the token's bytes in memory: the token is copied into the
// arena, in a run that doubles as it fills (in place while it is the arena's newest
// allocation), so a token of n bytes takes at most the larger of 64 bytes and 4n.
request_builder::joined request_builder::join_copy(std::span<const char> piece) noexcept {
  const std::size_t need = token_size_ + piece.size();
  if (need > max_head_)
    return joined::full;
  if (!copied_ || need > join_room_) {
    std::size_t room = need < 32 ? 64 : 2 * need;
    if (room > max_head_)
      room = max_head_;
    // the copy is the arena's, written through its own pointer's cast
    char* const current = const_cast<char*>(token_);
    if (copied_ && arena_->extend(current, join_room_, room)) {
      join_room_ = room;
    } else {
      auto* copy = static_cast<char*>(arena_->allocate(room, 1));
      if (copy == nullptr)
        return joined::full;
      if (token_size_ != 0)
        std::memcpy(copy, token_, token_size_);
      token_ = copy;
      join_room_ = room;
      copied_ = true;
    }
  }
  if (!piece.empty())
    std::memcpy(const_cast<char*>(token_) + token_size_, piece.data(), piece.size());
  token_size_ = need;
  return joined::partial;
}

void request_builder::rebase(const char* from, std::size_t size, const char* to) noexcept {
  request_head& out = *out_;
  move_view(out.method, from, size, to);
  move_view(out.target, from, size, to);
  move_view(out.host, from, size, to);
  for (std::uint32_t i = 0; i < out.field_count; ++i) {
    move_view(run_[i].name, from, size, to);
    move_view(run_[i].value, from, size, to);
  }
  move_view(name_, from, size, to);
  if (joining_ && !copied_) {
    std::string_view token(token_, token_size_);
    move_view(token, from, size, to);
    token_ = token.data();
  }
}

} // namespace vtr::http
