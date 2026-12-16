// The display on QEMU (decision 0108, item 28): the firmware's framebuffer found before
// ExitBootServices, mapped write-combining, and a text grid drawn on it. Every grid
// operation is also printed on the serial console as a `screen:` line, so the harness
// (tools/test-runner/screen_text.py, through qemu_run.py --screen-text) renders the same
// operations with its own model and font reader and compares the QMP screendump with it,
// pixel for pixel. Then the image waits for the harness's byte on the console (60 s at
// most) and exits.
//
// With VTR_DISPLAY_NONE the image expects no display (QEMU without a display device):
// display() must say why, with no error.
#include <cstddef>
#include <cstdint>
#include <new>
#include <span>
#include <string_view>
#include <vtr/allocators/pages.hpp>
#include <vtr/platform/platform.hpp>
#include <vtr/text_grid/grid.hpp>

namespace {
using namespace vtr;
namespace tg = vtr::text_grid;

// The console's input: one byte from the harness (COM1 on x86-64; QEMU virt's PL011, the
// device tree's /pl011@9000000, on AArch64).
bool console_byte() noexcept {
#if defined(__x86_64__)
  if ((platform::cpu::inb(0x3fd) & 1) == 0)
    return false;
  (void)platform::cpu::inb(0x3f8);
  return true;
#else
  volatile auto* pl011 = reinterpret_cast<volatile std::uint32_t*>(0x09000000);
  if ((pl011[0x18 / 4] & (1u << 4)) != 0) // FR.RXFE: nothing received
    return false;
  (void)pl011[0];
  return true;
#endif
}

[[maybe_unused]] bool wait_for_byte() noexcept {
  const platform::clock clock{};
  const auto deadline = clock.now() + time::seconds(60);
  while (clock.now() < deadline)
    if (console_byte())
      return true;
  return false;
}

// The grid and the serial console's record of what was done to it.
struct screen {
  tg::grid& grid;
  // The console's print has no precision (%.*s): the text goes out by write.
  static void record(const char* op, std::string_view text, tg::attribute a) {
    platform::print("screen: %s %u %u ", op, unsigned(a.foreground), unsigned(a.background));
    platform::write(text.data(), text.size());
    platform::write("\n");
  }
  void status(std::string_view text, tg::attribute a) {
    grid.status(text, a);
    record("status", text, a);
  }
  void write(std::string_view text, tg::attribute a) {
    grid.write(text, a);
    record("write", text, a);
  }
  void end() {
    grid.end_line();
    platform::print("screen: end\n");
  }
};

// Enough lines to scroll every display size the tests use, some long enough to wrap,
// in every colour, with the box-drawing set, the symbols and a malformed byte.
[[maybe_unused]] void draw(screen& s, std::uint32_t columns) {
  constexpr tg::attribute bar{tg::color::bright_white, tg::color::blue};
  s.status("vtr display demo  10.0.2.15  up 1s  requests 0  ntp ±0.4 ms", bar);
  const char* levels[] = {"debug", "info ", "warn ", "error"};
  const tg::color level_colors[] = {tg::color::bright_black, tg::color::green, tg::color::yellow,
                                    tg::color::bright_red};
  for (unsigned i = 0; i < 64; ++i) {
    char head[16];
    const std::size_t n =
        platform::format(head, sizeof head, "%02u.%03u ", i / 10, (i * 37) % 1000);
    s.write({head, n}, {tg::color::white, tg::color::black});
    s.write(levels[i % 4], {level_colors[i % 4], tg::color::black});
    s.write(" ", {});
    const auto colour = static_cast<tg::color>(1 + i % 15);
    switch (i % 8) {
    case 0:
      s.write("dhcp: bound 10.0.2.15/24 via 10.0.2.2, lease 86400 s", {colour, tg::color::black});
      break;
    case 1:
      s.write("┌─┬─┐ ├─┼─┤ └─┴─┘ │ ←↑→↓ ·…°µ ±×", {colour, tg::color::black});
      break;
    case 2:
      s.write("http: GET /items/42 HTTP/1.1 200 0.21 ms", {tg::color::black, colour});
      break;
    case 3:
      for (std::uint32_t c = 0; c < columns / 16 + 2; ++c) // longer than a row: wraps
        s.write("wrap-0123456789 ", {colour, tg::color::black});
      break;
    case 4:
      s.write("malformed \xff byte and a tab\there", {colour, tg::color::black});
      break;
    case 5:
      s.end(); // an empty line after this one
      break;
    default:
      s.write("ntp: offset ±12.5 ms, 3×4 polls", {colour, tg::color::black});
      break;
    }
    s.end();
  }
  s.status("vtr display demo  10.0.2.15  up 2s  requests 64  ntp ±0.4 ms", bar);
}
} // namespace

int vtr::platform::app_main() noexcept {
  const auto view = display();
#ifdef VTR_DISPLAY_NONE
  if (view) {
    print("display demo: a display was found where none was expected\n");
    return 1;
  }
  print("display: none (%s)\n", uefi::describe(view.error()));
  print("display demo ok\n");
  return 0;
#else
  if (!view) {
    print("display: none (%s)\n", uefi::describe(view.error()));
    return 1;
  }
  const auto base = reinterpret_cast<std::uintptr_t>(view->base);
#if defined(__x86_64__)
  const bool combining = x86_64::page_write_combining(base) &&
                         x86_64::page_write_combining(base + view->span_bytes() - 1);
#else
  const bool combining = aarch64::page_non_cacheable(base) &&
                         aarch64::page_non_cacheable(base + view->span_bytes() - 1);
#endif
  print("display: %ux%u, stride %u, %u bytes a pixel, masks %08x %08x %08x, at 0x%llx, %s\n",
        view->width, view->height, view->stride, unsigned(view->format.bytes),
        view->format.red_mask, view->format.green_mask, view->format.blue_mask,
        static_cast<unsigned long long>(base),
        combining ? "write-combining" : "not write-combining");
  const std::size_t cells = tg::cells_needed(*view);
  auto memory_for_cells =
      alloc::pages_provider::allocate(cells * sizeof(tg::cell), alignof(tg::cell));
  if (!memory_for_cells) {
    print("display demo: no memory for %zu cells\n", cells);
    return 1;
  }
  auto* storage = reinterpret_cast<tg::cell*>(memory_for_cells->data());
  tg::grid* grid = nullptr;
  alignas(tg::grid) static std::byte grid_storage[sizeof(tg::grid)];
  try {
    grid = new (grid_storage) tg::grid(*view, std::span<tg::cell>(storage, cells));
  } catch (const vtr::invalid_argument& e) {
    print("display demo: no grid: %s\n", e.what());
    return 1;
  }
  print("grid: %u columns, %u rows, scale %u\n", grid->layout().columns, grid->layout().rows,
        grid->layout().scale);
  screen s{*grid};
  draw(s, grid->layout().columns);
  const auto clock = platform::clock{};
  const auto t0 = clock.now();
  grid->paint();
  const auto painted_ns = (clock.now() - t0).ns;
  print("grid: painted %llu rows in %lld us, %llu scrolls, %llu wraps, %llu replaced\n",
        static_cast<unsigned long long>(grid->stats().rows_painted),
        static_cast<long long>(painted_ns / 1000),
        static_cast<unsigned long long>(grid->stats().scrolls),
        static_cast<unsigned long long>(grid->stats().wraps),
        static_cast<unsigned long long>(grid->stats().replaced));
  print("ready for a screendump\n");
  if (!wait_for_byte()) {
    print("display demo: no byte from the harness in 60 s\n");
    return 1;
  }
  print("display demo ok\n");
  return combining ? 0 : 1;
#endif
}
