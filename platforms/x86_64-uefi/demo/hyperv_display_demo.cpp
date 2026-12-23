// The firmware's framebuffer on Hyper-V, whose CPU may lack what display_demo needs: found
// before ExitBootServices, drawn on with text_grid, and read back, before the VMBus is
// connected, after it, and after a rest. Each time the same text is drawn into memory of the
// image's own, and the two are compared pixel for pixel. That shows that the framebuffer's
// memory holds what was drawn, not that a screen shows it.
//
// The paints are timed by the hypervisor's clock. The last picture stays up for `rest`.
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vtr/allocators/pages.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/hyperv/features.hpp>
#include <vtr/hyperv/hypercall.hpp>
#include <vtr/hyperv/reference_time.hpp>
#include <vtr/hyperv/synic.hpp>
#include <vtr/hyperv/timer.hpp>
#include <vtr/hyperv/vmbus.hpp>
#include <vtr/platform/platform.hpp>
#include <vtr/text_grid/grid.hpp>
#include <vtr/x86_64/x86_64.hpp>

namespace {
using namespace vtr;
using platform::print;
namespace tg = vtr::text_grid;

constexpr time::duration rest = time::seconds(8);
constexpr unsigned line = 9;

hyperv::page hypercall_code, reference_page, message_page, event_page;

struct guest {
  hyperv::features offered = hyperv::require_hyperv();
  hyperv::hypercall_page calls{offered, hypercall_code};
  hyperv::reference_clock clock{offered, reference_page};
  std::uint32_t vp = hyperv::vp_index(offered);
  hyperv::synic synic{offered, message_page, event_page};
  hyperv::idle_source idle{offered, synic};
  exec::executor ex{time::clock_ref(clock)};
  exec::interrupt_source irq{ex};
  hyperv::vmbus_interrupts interrupts{synic};
  std::array<hyperv::offer_slot, 32> offers;
  std::array<hyperv::gpadl_slot, 4> gpadls;
  hyperv::vmbus bus{ex, calls, synic, offers, gpadls};

  guest() {
    platform::set_interrupt_sink(&irq);
    synic.enable_source(hyperv::vmbus_source, x86_64::msi_vector_base + line);
  }
  ~guest() { platform::set_interrupt_sink(nullptr); }
};

std::span<std::byte> memory(std::size_t bytes) {
  const auto got = alloc::pages_provider::allocate(bytes, 4096);
  VTR_ASSERT(got.has_value());
  return {got->data(), bytes};
}

tg::grid grid_on(tg::framebuffer_view view) {
  const std::size_t cells = tg::cells_needed(view);
  auto* const first = reinterpret_cast<tg::cell*>(memory(cells * sizeof(tg::cell)).data());
  return tg::grid(view, std::span<tg::cell>(first, cells));
}

// The same view over memory of the image's own.
tg::framebuffer_view shadow_of(tg::framebuffer_view view) {
  view.base = memory(view.span_bytes()).data();
  return view;
}

class screen {
public:
  screen(const hyperv::reference_clock& clock, tg::framebuffer_view view)
      : clock_(&clock), view_(view), shadow_view_(shadow_of(view)), grid_(grid_on(view)),
        shadow_(grid_on(shadow_view_)) {
    print("grid: %u columns, %u rows, scale %u\n", grid_.layout().columns, grid_.layout().rows,
          grid_.layout().scale);
  }

  // A screenful of lines, painted at once.
  void fill(std::string_view stage) {
    write(stage);
    for (unsigned i = 0; i < grid_.layout().rows; ++i) {
      char text[64];
      const std::size_t n = platform::format(text, sizeof text, "line %u", i);
      write({text, n}, static_cast<tg::color>(1 + i % 15));
    }
    write(stage);
    report("whole screen", paint());
  }
  // Lines one at a time, each scrolling the screen, as a log under load draws them.
  void scroll(unsigned lines) {
    time::duration longest{}, sum{};
    for (unsigned i = 0; i < lines; ++i) {
      write("scrolled", static_cast<tg::color>(1 + i % 15));
      const time::duration took = paint();
      sum = sum + took;
      if (took > longest)
        longest = took;
    }
    print("display: %u scrolls, %lld us each, longest %lld us\n", lines,
          static_cast<long long>(sum.ns / lines / 1000),
          static_cast<long long>(longest.ns / 1000));
  }
  void status(std::string_view text) {
    grid_.status(text, bar);
    shadow_.status(text, bar);
    report("status line", paint());
  }

  // Reads the framebuffer back. False if a pixel is not what was drawn.
  bool same(const char* when) {
    std::uint64_t differ = 0;
    const time::instant start = clock_->now();
    for (std::uint32_t y = 0; y < view_.height; ++y)
      for (std::uint32_t x = 0; x < view_.width; ++x)
        differ += pixel(view_, x, y) != pixel(shadow_view_, x, y);
    print("display: %s: %llu of %llu pixels differ, read in %lld us\n", when,
          static_cast<unsigned long long>(differ),
          static_cast<unsigned long long>(std::uint64_t{view_.width} * view_.height),
          static_cast<long long>((clock_->now() - start).ns / 1000));
    return differ == 0;
  }

private:
  static constexpr tg::attribute bar{tg::color::bright_white, tg::color::blue};

  static std::uint32_t pixel(const tg::framebuffer_view& view, std::uint32_t x, std::uint32_t y) {
    const std::size_t at = (std::size_t{y} * view.stride + x) * view.format.bytes;
    std::uint32_t value = 0;
    for (std::size_t i = 0; i < view.format.bytes; ++i) {
      const auto byte = *const_cast<const volatile std::byte*>(view.base + at + i);
      value |= std::to_integer<std::uint32_t>(byte) << (8 * i);
    }
    return value;
  }
  void write(std::string_view text, tg::color colour = tg::color::bright_white) {
    for (tg::grid* on : {&grid_, &shadow_}) {
      on->write(text, {colour, tg::color::black});
      on->end_line();
    }
  }
  time::duration paint() {
    const time::instant start = clock_->now();
    grid_.paint();
    const time::duration took = clock_->now() - start;
    shadow_.paint();
    return took;
  }
  static void report(const char* what, time::duration took) {
    print("display: %s painted in %lld us\n", what, static_cast<long long>(took.ns / 1000));
  }

  const hyperv::reference_clock* clock_;
  tg::framebuffer_view view_, shadow_view_;
  tg::grid grid_, shadow_;
};

task<void> connect(guest& g) {
  try {
    const auto version = co_await g.bus.connect({.vp = g.vp});
    const auto number = static_cast<std::uint32_t>(version.value_or(hyperv::vmbus_version{}));
    print("vmbus: version %u.%u\n", number >> 16, number & 0xffff);
  } catch (const failure& refused) {
    print("vmbus: %s\n", refused.what());
  }
}
task<void> wait(guest& g) { co_await g.ex.sleep_for(rest); }

void run(guest& g, task<void> work) {
  exec::run(g.ex, std::move(work), g.idle, g.irq, g.bus, g.interrupts);
}

int show() {
  const auto view = platform::display();
  if (!view) {
    print("display: none (%s)\n", uefi::describe(view.error()));
    return 1;
  }
  const auto base = reinterpret_cast<std::uintptr_t>(view->base);
  const bool combining = x86_64::page_write_combining(base) &&
                         x86_64::page_write_combining(base + view->span_bytes() - 1);
  print("display: %ux%u, stride %u, %u bytes a pixel, masks %08x %08x %08x, at 0x%llx, %s\n",
        view->width, view->height, view->stride, unsigned(view->format.bytes),
        view->format.red_mask, view->format.green_mask, view->format.blue_mask,
        static_cast<unsigned long long>(base),
        combining ? "write-combining" : "not write-combining");

  guest g;
  screen on(g.clock, *view);
  on.fill("before the VMBus");
  bool ok = on.same("before the VMBus");
  run(g, connect(g));
  ok = on.same("the VMBus connected") && ok;
  on.fill("after the VMBus");
  on.scroll(100);
  on.status("vtr on Hyper-V");
  ok = on.same("drawn beside the VMBus") && ok;
  print("display: the picture stays\n");
  run(g, wait(g));
  ok = on.same("after a rest") && ok;
  print(ok ? "hyperv display demo ok\n" : "hyperv display demo FAILED\n");
  return ok ? 0 : 1;
}
} // namespace

int vtr::platform::app_main() noexcept {
  try {
    return show();
  } catch (const failure& failed) {
    print("display demo refused: %s\n", failed.what());
    return 1;
  }
}
