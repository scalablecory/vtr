// The buffered response's paths past its buffer and its inline fields (handler.hpp holds
// their contracts): out of line and cold, so a response that fits pays a compare and a call.
#include <cstring>
#include <span>
#include <vtr/http/handler.hpp>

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

} // namespace vtr::http
