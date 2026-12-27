// vtr::platform::print_trace, on every board (decision 0257 items 12 to 15), and the trace of
// a panic in an image that links this file: both go through an interrupt into the code that
// it interrupted.
//
// Pay for use: the file is linked by a call of print_trace, or by the linker option with
// which cmake/vtr-native.cmake asks for `vtr_crash_callers`. Any other image has neither this
// nor the interrupt entries' unwind tables (`vtr_interrupted_frames`, each HAL's
// interrupted_frames.cpp), and its panic the short trace of runtime.cpp.
#include <cstddef>
#include <cstdint>
#include <vtr/platform/platform.hpp>
#include <vtr/unwind/abi.hpp>

// NOLINTBEGIN(hicpp-no-assembler)
asm(".globl vtr_crash_callers\n\t"
    ".set vtr_crash_callers, 0\n\t"
#if !defined(__arm__) // the walk itself knows a Cortex-M's exception frame
    ".globl vtr_interrupted_frames\n\t"
#endif
);
// NOLINTEND(hicpp-no-assembler)

#if __SIZEOF_POINTER__ == 8
// The image's identity (runtime.cpp). A 32-bit image has none: it runs where it was linked.
extern "C" std::size_t vtr_image_line(char* out, std::size_t size) noexcept;
// A frame's name, from the image's table (frame_names.cpp); null in an image without it.
extern "C" [[gnu::weak]] std::size_t vtr_frame_name(std::uintptr_t pc, bool exact, char* out,
                                                    std::size_t size) noexcept;
#endif

namespace {

using vtr::unwind::reason;

constexpr unsigned most_frames = 24;

// Whether the unwind tables are true at every instruction of a function. On Arm the
// compilers describe the stack only between a function's first and last instructions.
#if defined(__x86_64__) || defined(__riscv)
constexpr bool exact_tables = true;
#else
constexpr bool exact_tables = false;
#endif

// The caller of the image's first function, besides 0: what a Cortex-M's lr holds at reset
// (all ones, whose lowest bit is no part of an address).
constexpr std::uintptr_t start_of_all = sizeof(void*) == 4 ? 0xfffffffe : 0;

// A frame's name (frame_names.cpp, in a 64-bit image that carries its table), after its
// address; none in another. Mirrored in runtime.cpp: change both.
constexpr std::size_t name_room = 160;
bool name_of([[maybe_unused]] std::uintptr_t pc, [[maybe_unused]] bool exact,
             char (&out)[name_room]) noexcept {
  out[0] = '\0';
#if __SIZEOF_POINTER__ == 8
  return vtr_frame_name != nullptr && vtr_frame_name(pc, exact, out, name_room) != 0;
#else
  return false;
#endif
}

struct walk {
  unsigned skip = 0; // frames that are not printed: print_trace's own
  unsigned frame = 0;
  bool interrupted = false; // the frame before this one was
};

reason print_frame(vtr::unwind::context* frame, void* argument) noexcept {
  auto& w = *static_cast<walk*>(argument);
  if (w.skip != 0) {
    --w.skip;
    return reason::no_reason;
  }
  int interrupted = 0;
  const std::uintptr_t pc = _Unwind_GetIPInfo(frame, &interrupted);
  if (pc == 0 || pc == start_of_all || w.frame == most_frames)
    return reason::end_of_stack;
  if (w.interrupted && !exact_tables)
    vtr::platform::print("  (the next lines can be wrong: that function may have been in its first "
                         "or last instructions)\n");
  w.interrupted = interrupted != 0;
  char name[name_room];
  const bool named = name_of(pc, w.interrupted, name);
  vtr::platform::print("  #%u 0x%lx%s%s%s\n", w.frame++, static_cast<unsigned long>(pc),
                       w.interrupted ? " (interrupted)" : "", named ? " " : "", name);
  // Interrupted in a handler (hal/aarch64): its stack is not known.
  if (w.interrupted && _Unwind_GetCFA(frame) == 0) {
    vtr::platform::print("  (in an interrupt handler: its callers are not known)\n");
    return reason::end_of_stack;
  }
  return reason::no_reason;
}

#if __SIZEOF_POINTER__ == 8
void print_image_line() noexcept {
  char image[96];
  image[vtr_image_line(image, sizeof image - 1)] = '\0';
  vtr::platform::print("image: %s\n", image);
}
#endif

} // namespace

namespace vtr::platform {

[[gnu::noinline]] void print_trace() noexcept {
#if __SIZEOF_POINTER__ == 8
  print_image_line();
#endif
  print("trace:\n");
  walk w{.skip = 1};
  (void)_Unwind_Backtrace(print_frame, &w);
}

} // namespace vtr::platform

#if __SIZEOF_POINTER__ == 8
// In place of runtime.cpp's weak one, for a trace that goes through an interrupt. Mirrored in
// platforms/uefi-common/src/runtime.cpp: change both. (A microcontroller board's panic prints
// no trace: its runtime.cpp.)
extern "C" [[noreturn]] void vtr_panic_handler(const char* message, const char* file,
                                               unsigned line) noexcept {
  vtr::platform::disable_interrupts();
  vtr::platform::console_try_again();
  vtr::platform::print("\nvtr panic: %s (%s:%u)\n", message, file, line);
  static bool panicking = false; // a fault in the walk below panics again, and stops there
  if (!panicking) {
    panicking = true;
    print_image_line();
    vtr::platform::print("trace (the panic first):\n");
    walk w;
    (void)_Unwind_Backtrace(print_frame, &w);
#if VTR_ASYNC_FRAMES
    // The coroutines: throw-trace's, in an image with the capture (vtr/core/panic.hpp).
    if (vtr_panic_async_trace != nullptr)
      vtr_panic_async_trace();
#endif
  }
  vtr::platform::finish(1);
}
#endif
