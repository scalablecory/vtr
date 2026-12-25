// What a new board still has to supply, said by the compiler in one sentence for each part.
//
//   struct my_board {
//     using dma_memory = ...;   // machine::dma_memory
//     using console = ...;      // machine::console
//   };
//   static_assert(machine::board_check<my_board, machine::has_dma, machine::has_console>);
//
// Name the parts that the drivers on the board need. Each is a type inside the board's own, with
// the name that its sentence says. Nothing here adds code: the types are looked at, not used.
#pragma once

#include <vtr/machine/machine.hpp>

namespace vtr::machine {

// Whether the board has a part, for board_check. To ask is to get the sentence: a board that
// lacks the part does not compile. A part of your own is such a template too, with a `value`.
template <class Board>
struct has_dma {
  static constexpr bool there = requires { typename Board::dma_memory; };
  static_assert(there, "the board has no type `dma_memory`: how its memory looks to a device");
  static constexpr bool fits = [] {
    if constexpr (there)
      return dma_memory<typename Board::dma_memory>;
    return true;
  }();
  static_assert(fits, "the board's `dma_memory` lacks `phys_of`, `coherent`, `clean` or "
                      "`invalidate`, or has one in another form (machine::dma_memory)");
  static constexpr bool value = there && fits;
};

// As has_dma, for a console.
template <class Board>
struct has_console {
  static constexpr bool there = requires { typename Board::console; };
  static_assert(there, "the board has no type `console`: where its texts go");
  static constexpr bool fits = [] {
    if constexpr (there)
      return console<typename Board::console>;
    return true;
  }();
  static_assert(fits, "the board's `console` has no `void write(std::string_view)` "
                      "(machine::console)");
  static constexpr bool value = there && fits;
};

// As has_dma, for the mapping of device registers.
template <class Board>
struct has_mmio {
  static constexpr bool there = requires { typename Board::mmio_mapper; };
  static_assert(there, "the board has no type `mmio_mapper`: what maps a device's registers");
  static constexpr bool fits = [] {
    if constexpr (there)
      return mmio_mapper<typename Board::mmio_mapper>;
    return true;
  }();
  static_assert(fits, "the board's `mmio_mapper` cannot be called with a phys_addr and a size, "
                      "or gives no pointer (machine::mmio_mapper)");
  static constexpr bool value = there && fits;
};

// Whether `Board` has each of `Parts`: true, or it does not compile.
template <class Board, template <class> class... Parts>
inline constexpr bool board_check = (Parts<Board>::value && ...);

} // namespace vtr::machine
