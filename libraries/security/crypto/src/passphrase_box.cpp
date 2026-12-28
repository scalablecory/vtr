// The file of crypto::passphrase_box: its header, its key, and the form in the caller's room. The
// format is in passphrase_box.hpp.
#include <algorithm>
#include <vtr/crypto/bytes.hpp>
#include <vtr/crypto/passphrase_box.hpp>

namespace vtr::crypto {

namespace {
constexpr std::string_view magic = "vtrlock1";
constexpr std::size_t memory_at = 8, passes_at = 12, lanes_at = 16, salt_at = 20;
static_assert(salt_at + detail::passphrase_header::salt_size == detail::passphrase_header::size);
} // namespace

void detail::passphrase_header::write(std::span<std::byte, size> out) const noexcept {
  std::ranges::copy(std::as_bytes(std::span(magic)), out.begin());
  store_le32(&out[memory_at], cost.memory_kib);
  store_le32(&out[passes_at], cost.passes);
  store_le32(&out[lanes_at], cost.lanes);
  std::ranges::copy(salt, out.begin() + salt_at);
}

std::expected<detail::passphrase_header, passphrase_not_opened>
detail::passphrase_header::read(std::span<const std::byte> file, std::uint64_t most_blocks,
                                std::uint64_t most_work_kib) noexcept {
  const auto no = [](passphrase_refusal why, argon2_cost asked = {}) {
    return std::unexpected(passphrase_not_opened{why, asked});
  };
  if (file.size() < magic.size() || as_text(file.first(magic.size())) != magic)
    return no(passphrase_refusal::not_locked_so);
  if (file.size() < passphrase_box::overhead)
    return no(passphrase_refusal::wrong_or_damaged);
  passphrase_header header{.cost = {.memory_kib = load_le32(&file[memory_at]),
                                    .passes = load_le32(&file[passes_at]),
                                    .lanes = load_le32(&file[lanes_at])},
                           .salt = {}};
  if (!header.cost.valid()) // no cost that somebody could have locked it with
    return no(passphrase_refusal::wrong_or_damaged);
  if (header.cost.blocks() > most_blocks || header.cost.work_kib() > most_work_kib)
    return no(passphrase_refusal::too_costly, header.cost);
  std::ranges::copy(file.subspan(salt_at, salt_size), header.salt.begin());
  return header;
}

box::key detail::passphrase_header::key(input words, std::span<argon2_block> memory) const {
  secret<box::key::size_bytes> bytes;
  argon2id(bytes.view(), words, salt, cost, memory);
  return box::key::from_bytes(bytes.view());
}

void passphrase_box::check_room(std::span<const std::byte> room, input name, input file) {
  const std::size_t content = file.size() - overhead;
  if (room.size() < content)
    raise<out_of_space>(errc::no_space);
  if (!detail::apart(name.view(), room.first(content)))
    raise<invalid_argument>(errc::invalid_argument);
}

std::span<std::byte> passphrase_box::lock(std::span<std::byte> room, input name,
                                          input content) const {
  constexpr std::size_t start = detail::passphrase_header::size;
  if (room.size() < start)
    raise<out_of_space>(errc::no_space);
  if (!detail::apart(name.view(), room.first(start)))
    raise<invalid_argument>(errc::invalid_argument);
  const auto locked = box_.lock(room.subspan(start), name, content);
  // After the content has been read, which may have lain here.
  header_.write(room.first<start>());
  return room.first(start + locked.size());
}

} // namespace vtr::crypto
