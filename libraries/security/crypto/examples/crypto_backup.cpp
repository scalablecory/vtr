// Locks a file before it goes to somebody else's disk. Only the key opens it again, and only
// if it is unchanged and is the file that it says it is.
#include "system_entropy.hpp"
#include <cstddef>
#include <optional>
#include <print>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/crypto/chacha20_poly1305.hpp>
#include <vtr/crypto/secret.hpp>

namespace crypto = vtr::crypto;

// guide: box
using cipher = crypto::chacha20_poly1305;
using key = crypto::secret<cipher::key_size>; // 32 bytes, zeros until it is filled
using byte_view = std::span<const std::byte>;
using maybe_bytes = std::optional<std::vector<std::byte>>;

byte_view bytes(std::string_view text) { return std::as_bytes(std::span(text)); }

// The nonce, then the locked content and the tag: 28 bytes more than the content. The name
// is not in it, but `open` works only with the same one. It is what the standard calls
// associated data: any bytes, and no secret. Nothing when the system gave no random bytes,
// or the content is over 256 GiB.
[[nodiscard]] maybe_bytes lock(const key& k, std::string_view name, byte_view content) {
  std::vector<std::byte> box(cipher::nonce_size + content.size() + cipher::tag_size);
  const auto nonce = std::span(box).first<cipher::nonce_size>();
  system_entropy chance;
  if (!chance.fill(nonce)) // a new one for each box: never the same twice with one key
    return std::nullopt;
  if (!cipher(k.view()).seal(nonce, bytes(name), content,
                             std::span(box).subspan(cipher::nonce_size)))
    return std::nullopt;
  return box;
}

// The content. Nothing: another key, another name, or not a byte of it can be believed.
[[nodiscard]] maybe_bytes open(const key& k, std::string_view name, byte_view box) {
  if (box.size() < cipher::nonce_size + cipher::tag_size)
    return std::nullopt;
  std::vector<std::byte> content(box.size() - cipher::nonce_size - cipher::tag_size);
  if (!cipher(k.view()).open(box.first<cipher::nonce_size>(), bytes(name),
                             box.subspan(cipher::nonce_size), content))
    return std::nullopt;
  return content;
}
// guide: end

// guide: use
int main() {
  key mine;
  system_entropy chance;
  if (!chance.fill(mine.view())) // once in the life of the key; then keep it somewhere safe
    return 1;

  constexpr std::string_view letter = "We meet at 8.";
  auto box = lock(mine, "letter.txt", bytes(letter));
  if (!box)
    return 1;
  std::println("{} bytes became {}", letter.size(), box->size());

  const auto say = [&](std::string_view what, const key& k, std::string_view name) {
    const auto content = open(k, name, *box);
    std::println(
        "{}: {}", what,
        !content ? "refused"
                 : std::string(reinterpret_cast<const char*>(content->data()), content->size()));
  };
  say("my key", mine, "letter.txt");
  say("as another file", mine, "will.txt");
  key other;
  if (!chance.fill(other.view()))
    return 1;
  say("another key", other, "letter.txt");
  (*box)[20] ^= std::byte{1};
  say("one bit changed", mine, "letter.txt");
}
// guide: end
