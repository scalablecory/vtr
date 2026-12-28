// crypto::box's forms that work in the caller's room. See box.hpp.
#include <algorithm>
#include <array>
#include <cstring>
#include <vtr/core/failure.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/crypto/box.hpp>

namespace vtr::crypto {

namespace {
constexpr std::size_t nonce_size = box::cipher::nonce_size;

// The first `size` bytes of `room`. Throws: `out_of_space` when it has fewer, and
// `invalid_argument` when `name` lies in them.
std::span<std::byte> place(std::span<std::byte> room, std::size_t size, input name) {
  if (room.size() < size)
    raise<out_of_space>(errc::no_space);
  const auto out = room.first(size);
  if (!detail::apart(name.view(), out))
    raise<invalid_argument>(errc::invalid_argument);
  return out;
}

void move(std::span<std::byte> to, std::span<const std::byte> from) noexcept {
  if (!from.empty())
    std::memmove(to.data(), from.data(), from.size());
}
} // namespace

std::size_t box::size_for(input content) {
  if (content.size() > cipher::max_message)
    raise<invalid_argument>(errc::invalid_argument);
  return content.size() + overhead;
}

std::span<std::byte> box::lock(std::span<std::byte> room, const to_lock& what) const {
  const input name = what.name, content = what.content;
  const auto out = place(room, size_for(content), name);
  // Into its own array first: nothing in `room` changes when there is no nonce.
  std::array<std::byte, nonce_size> nonce;
  detail::fill_or_raise(chance_, nonce);
  const auto sealed = out.subspan(nonce_size);
  move(sealed, content.view());
  std::ranges::copy(nonce, out.begin());
  const bool good = cipher_.seal(nonce, name.view(), sealed.first(content.size()), sealed);
  VTR_ASSERT(good); // the sizes and the places were checked above
  return out;
}

std::optional<std::span<std::byte>> box::open(std::span<std::byte> room, input name,
                                              input locked) const {
  if (locked.size() < overhead)
    return std::nullopt;
  const auto out = place(room, locked.size() - overhead, name);
  // Its own copy: the content may go where the nonce is.
  std::array<std::byte, nonce_size> nonce;
  std::ranges::copy(locked.view().first(nonce_size), nonce.begin());
  const auto sealed = locked.view().subspan(nonce_size);
  if (locked.size() - overhead > cipher::max_message ||
      !cipher_.genuine(nonce, name.view(), sealed))
    return std::nullopt;
  move(out, sealed.first(out.size()));
  chacha20_xor(std::span<const std::byte, cipher::key_size>(cipher_.key_), nonce, 1, out, out);
  return out;
}

} // namespace vtr::crypto
