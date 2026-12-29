// The buffered response's paths past its buffer and its inline fields (handler.hpp holds
// their contracts): out of line and cold, so a response that fits pays a compare and a call.
#include <cstring>
#include <span>
#include <string_view>
#include <vtr/charconv/integer.hpp>
#include <vtr/http/server.hpp>

namespace vtr::http {

[[gnu::cold]] bool response_fields::add_more(field f) noexcept {
  if (!more_.add(response_more::list::fields, {extra_, extra_count_}, f))
    return false;
  ++extra_count_;
  return true;
}

[[gnu::cold]] bool response::write_more(std::string_view s) noexcept {
  if (forwarded_)
    return false;
  // Here only when `s` is longer than the buffer's room: the rest goes to further buffers
  // first, so a refusal leaves the body as it was.
  const std::uint32_t room = buf_->tailroom();
  const std::span<const std::byte> bytes = std::as_bytes(std::span(s.data(), s.size()));
  if (!more_.append(response_more::part::body, bytes.subspan(room)))
    return false;
  if (room != 0)
    std::memcpy(buf_->append(room).data(), s.data(), room);
  return true;
}

void detail::end_reply(response_more& more, retained& refund) noexcept {
  more.reset();
  refund.release();
}

bool detail::asks_for_head(std::string_view unread) noexcept {
  const std::size_t begins = unread.find_first_not_of("\r\n");
  return begins != std::string_view::npos && unread.substr(begins).starts_with("HEAD ");
}

void detail::busy_head(vtr::lease& reply, std::uint16_t status, std::string_view type) noexcept {
  char head[response::header_room];
  std::size_t size = 0;
  bool fits = true;
  const auto put = [&](std::string_view s) {
    fits = fits && s.size() <= sizeof head - size;
    if (fits)
      std::memcpy(head + size, s.data(), s.size());
    size += fits ? s.size() : 0;
  };
  const auto put_number = [&](std::uint32_t v) {
    char d[charconv::max_integer_chars<std::uint32_t>];
    put({d, charconv::format_integer(v, d)});
  };
  put("HTTP/1.1 ");
  put_number(status);
  put(" ");
  put(reason_phrase(status));
  put("\r\nContent-Type: ");
  put(type);
  put("\r\nContent-Length: ");
  put_number(reply.size());
  put("\r\nRetry-After: 1\r\nConnection: close\r\n\r\n");
  if (fits && size <= reply.headroom())
    std::memcpy(reply.prepend(static_cast<std::uint32_t>(size)).data(), head, size);
  else
    reply = {};
}

} // namespace vtr::http
