// The file of crypto::passphrase_box: its header, its key, and the form in the caller's room. The
// format is in passphrase_box.hpp.
#include <algorithm>
#include <vtr/crypto/bytes.hpp>
#include <vtr/crypto/detail/declassify.hpp>
#include <vtr/crypto/passphrase_box.hpp>

namespace vtr::crypto {

namespace {
constexpr std::string_view magic = "vtrlock1";
constexpr std::size_t memory_at = 8, passes_at = 12, lanes_at = 16, salt_at = 20, check_at = 36;
static_assert(salt_at + detail::passphrase_header::salt_size == check_at);
static_assert(check_at + detail::passphrase_keys::check_size == detail::passphrase_header::size);
} // namespace

void detail::passphrase_header::write(std::span<std::byte, size> out) const noexcept {
  std::ranges::copy(std::as_bytes(std::span(magic)), out.begin());
  store_le32(&out[memory_at], cost.memory_kib);
  store_le32(&out[passes_at], cost.passes);
  store_le32(&out[lanes_at], cost.lanes);
  std::ranges::copy(salt, out.begin() + salt_at);
  std::ranges::copy(check, out.begin() + check_at);
}

std::expected<detail::passphrase_header, passphrase_not_opened>
detail::passphrase_header::read(std::span<const std::byte> file, std::uint64_t most_blocks,
                                std::uint64_t most_work_kib) noexcept {
  const auto no = [](passphrase_refusal why, argon2_cost asked = {0, 0, 0}) {
    return std::unexpected(passphrase_not_opened{why, asked});
  };
  if (file.size() < magic.size() || as_text(file.first(magic.size())) != magic)
    return no(passphrase_refusal::not_locked_so);
  if (file.size() < passphrase_box::overhead)
    return no(passphrase_refusal::cut_short);
  passphrase_header header{.cost = {.memory_kib = load_le32(&file[memory_at]),
                                    .passes = load_le32(&file[passes_at]),
                                    .lanes = load_le32(&file[lanes_at])},
                           .salt = {},
                           .check = {}};
  if (!header.cost.valid()) // no cost that somebody could have locked it with
    return no(passphrase_refusal::wrong_passphrase);
  if (header.cost.blocks() > most_blocks || header.cost.work_kib() > most_work_kib)
    return no(passphrase_refusal::too_costly, header.cost);
  std::ranges::copy(file.subspan(salt_at, header.salt.size()), header.salt.begin());
  std::ranges::copy(file.subspan(check_at, header.check.size()), header.check.begin());
  return header;
}

detail::passphrase_keys detail::passphrase_header::keys(input words,
                                                        std::span<argon2_block> memory) const {
  constexpr std::size_t key_size = box::key::size_bytes;
  secret<key_size + passphrase_keys::check_size> both;
  argon2id(both.view(), words, salt, cost, memory);
  passphrase_keys out{box::key::from_bytes(both.view().first(key_size)), {}};
  std::ranges::copy(both.view().subspan(key_size), out.check.begin());
  return out;
}

bool passphrase_box::are_right(const detail::passphrase_keys& found,
                               const detail::passphrase_header& header) noexcept {
  bool same = equal(found.check, header.check);
  detail::declassify(same);
  return same;
}

void passphrase_box::check_room(std::span<const std::byte> room, input name, input file) {
  const std::size_t content = file.size() - overhead;
  if (room.size() < content)
    raise<out_of_space>(errc::no_space);
  if (!detail::apart(name.view(), room.first(content)))
    raise<invalid_argument>(errc::invalid_argument);
}

std::span<std::byte> passphrase_box::lock(std::span<std::byte> room, to_lock&& what) const {
  constexpr std::size_t start = detail::passphrase_header::size;
  if (room.size() < start)
    raise<out_of_space>(errc::no_space);
  if (!detail::apart(what.name.view(), room.first(start)))
    raise<invalid_argument>(errc::invalid_argument);
  const auto locked = box_.lock(room.subspan(start), static_cast<to_lock&&>(what));
  // After the content has been read, which may have lain here.
  header_.write(room.first<start>());
  return room.first(start + locked.size());
}

} // namespace vtr::crypto
