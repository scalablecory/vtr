// Prints the way to where the program is, in an image on a board. The caller gives the board's
// print; what it prints is for tools/symbolize/symbolize.py.

// guide: image
#include <cstddef>
#include <cstdint>
#include <vtr/unwind/abi.hpp>

// "build ID at 0xSTART". The board's code has it, and no header declares it.
extern "C" std::size_t vtr_image_line(char* out, std::size_t size) noexcept;

struct way {
  void (*print)(const char* format, ...) noexcept;
  unsigned frames = 0;
};

vtr::unwind::reason print_frame(vtr::unwind::context* frame, void* argument) {
  auto& to_here = *static_cast<way*>(argument);
  const std::uintptr_t address = _Unwind_GetIP(frame);
  if (address == 0) // nobody called this one
    return vtr::unwind::reason::end_of_stack;
  to_here.print("#%u 0x%lx\n", to_here.frames++, static_cast<unsigned long>(address));
  return vtr::unwind::reason::no_reason;
}

void print_way_here(way to_here) { // print_way_here({vtr::platform::print})
  char image[96] = {};
  vtr_image_line(image, sizeof image - 1);
  to_here.print("image: %s\n", image);
  _Unwind_Backtrace(print_frame, &to_here);
}
// guide: end
