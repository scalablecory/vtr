// The bodies of board.hpp's functions, and the words for each board that a program does not run on.
// Their declarations and contracts are in `../board.hpp`, which includes this file at its end.
#pragma once

#include <vtr/raspberry_pi/board.hpp>

namespace vtr::raspberry_pi {

namespace detail {

[[noreturn, gnu::cold, gnu::noinline]] inline void raise_firmware(bcm2835::firmware_error why) {
  const firmware_failure code = as_failure(why);
  if (to_errc(code) == vtr::errc::unsupported)
    vtr::raise<vtr::invalid_argument>(code);
  vtr::raise<vtr::io_failure>(code);
}

// The sentence with a board's name in it, made by the compiler.
inline constexpr std::string_view other_board_begins =
    "the program was made for another board: this one is a ";
template <bcm2835::board_type Type>
inline constexpr auto other_board_words = [] {
  constexpr std::string_view name = bcm2835::board_name(Type);
  std::array<char, other_board_begins.size() + name.size() + 1> words{};
  std::size_t at = 0;
  for (const char c : other_board_begins)
    words[at++] = c;
  for (const char c : name)
    words[at++] = c;
  return words;
}();

inline constexpr std::size_t board_types =
    static_cast<std::size_t>(bcm2835::board_type::cm5_lite) + 1;
template <bcm2835::board_type Type>
constexpr const char* other_board_sentence() noexcept {
  if constexpr (bcm2835::board_name(Type) == bcm2835::board_name(bcm2835::board_type::unknown))
    return "the program was made for another board, and does not know this one";
  else
    return other_board_words<Type>.data();
}
template <std::size_t... Types>
constexpr std::array<const char*, sizeof...(Types)>
all_other_boards(std::index_sequence<Types...>) noexcept {
  return {other_board_sentence<static_cast<bcm2835::board_type>(Types)>()...};
}

} // namespace detail

inline const char* describe(other_board which) noexcept {
  static constexpr auto words =
      detail::all_other_boards(std::make_index_sequence<detail::board_types>{});
  const auto type = static_cast<std::size_t>(which);
  return type < words.size() ? words[type]
                             : detail::other_board_sentence<bcm2835::board_type::unknown>();
}

template <machine::dma_memory Memory, class Chip>
const bcm2835::board_revision& board<Memory, Chip>::check() {
  if (!revision_) {
    const auto code = firmware_.board_revision();
    if (!code)
      detail::raise_firmware(code.error());
    revision_ = bcm2835::decode_revision(*code);
  }
  if (revision_->soc != model_.chip)
    vtr::raise<vtr::invalid_argument>(static_cast<other_board>(revision_->type));
  return *revision_;
}

} // namespace vtr::raspberry_pi
